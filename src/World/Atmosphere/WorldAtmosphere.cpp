#include "World/Atmosphere/WorldAtmosphere.h"

#include "Creatures/Core/Creature.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Environment/WeatherAutoController.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include "WorldGen/Sampling/ClimateSampler.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace cutum
{

namespace
{

constexpr float kSecondsPerMinute = 60.0f;
constexpr float kMinDayLengthMinutes = 1.0f;
constexpr float kStarOrbitPeriodDays = 0.997f;
constexpr float kStarOrbitPhase = 0.25f;

float Clamp01(float value) { return std::clamp(value, 0.0f, 1.0f); }

float Smoothstep(float edge0, float edge1, float x)
{
  if (edge1 <= edge0)
  {
    return x >= edge1 ? 1.0f : 0.0f;
  }
  const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

float Wrap01(float value)
{
  if (!std::isfinite(value))
  {
    return 0.0f;
  }
  const float wrapped = std::fmod(value, 1.0f);
  return wrapped < 0.0f ? wrapped + 1.0f : wrapped;
}

std::string NormalizeToken(std::string value)
{
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char ch)
                 { return static_cast<char>(std::tolower(ch)); });
  return value;
}

glm::mat3 BuildCelestialFrameRotation(float periodDays, float phase,
                                      float inclinationDeg, float longitudeDeg,
                                      double totalDays)
{
  const double period = std::max(0.01, static_cast<double>(periodDays));
  const double turns =
      std::fmod(totalDays / period + static_cast<double>(phase), 1.0);
  const float theta = static_cast<float>(turns * 6.283185307179586);
  const float c = std::cos(theta);
  const float s = std::sin(theta);
  // R_z(theta): XY phase (column-major)
  const glm::mat3 rPhase(glm::vec3(c, s, 0.0f), glm::vec3(-s, c, 0.0f),
                         glm::vec3(0.0f, 0.0f, 1.0f));
  const float inc = glm::radians(inclinationDeg);
  const float cosI = std::cos(inc);
  const float sinI = std::sin(inc);
  // R_x(inclination)
  const glm::mat3 rInc(glm::vec3(1.0f, 0.0f, 0.0f),
                       glm::vec3(0.0f, cosI, sinI),
                       glm::vec3(0.0f, -sinI, cosI));
  const float lon = glm::radians(longitudeDeg);
  const float cosL = std::cos(lon);
  const float sinL = std::sin(lon);
  // R_y(longitude)
  const glm::mat3 rLon(glm::vec3(cosL, 0.0f, -sinL),
                       glm::vec3(0.0f, 1.0f, 0.0f),
                       glm::vec3(sinL, 0.0f, cosL));
  return rLon * rInc * rPhase;
}

glm::vec3 ComputeCelestialDirection(const WorldCelestialBodyVisual &body,
                                    double totalDays)
{
  const glm::mat3 rot = BuildCelestialFrameRotation(
      body.OrbitPeriodDays, body.OrbitPhase, body.OrbitInclinationDeg,
      body.OrbitLongitudeDeg, totalDays);
  glm::vec3 out = rot * glm::vec3(1.0f, 0.0f, 0.0f);
  if (!std::isfinite(out.x) || !std::isfinite(out.y) || !std::isfinite(out.z))
  {
    out = glm::vec3(0.0f, 1.0f, 0.0f);
  }
  const float len = glm::length(out);
  if (len <= 1e-5f)
  {
    return glm::vec3(0.0f, 1.0f, 0.0f);
  }
  return out / len;
}

float WeatherToCloudiness(WorldWeatherType weather)
{
  switch (weather)
  {
  case WorldWeatherType::Cloudy:
    return 0.55f;
  case WorldWeatherType::Rain:
    return 0.75f;
  case WorldWeatherType::Storm:
    return 0.95f;
  case WorldWeatherType::Snow:
    return 0.8f;
  case WorldWeatherType::Clear:
  default:
    return 0.1f;
  }
}

float WeatherToPrecip(WorldWeatherType weather)
{
  switch (weather)
  {
  case WorldWeatherType::Rain:
    return 0.6f;
  case WorldWeatherType::Storm:
    return 1.0f;
  case WorldWeatherType::Snow:
    return 0.55f;
  case WorldWeatherType::Cloudy:
  case WorldWeatherType::Clear:
  default:
    return 0.0f;
  }
}

float WeatherToFog(WorldWeatherType weather)
{
  switch (weather)
  {
  case WorldWeatherType::Cloudy:
    return 1.05f;
  case WorldWeatherType::Rain:
    return 1.2f;
  case WorldWeatherType::Storm:
    return 1.35f;
  case WorldWeatherType::Snow:
    return 1.25f;
  case WorldWeatherType::Clear:
  default:
    return 1.0f;
  }
}

float WeatherToWind(WorldWeatherType weather)
{
  switch (weather)
  {
  case WorldWeatherType::Storm:
    return 1.0f;
  case WorldWeatherType::Rain:
    return 0.65f;
  case WorldWeatherType::Cloudy:
    return 0.45f;
  case WorldWeatherType::Snow:
    return 0.35f;
  case WorldWeatherType::Clear:
  default:
    return 0.2f;
  }
}

} // namespace

std::string UWorldAtmosphere::WeatherTypeToString(WeatherType value)
{
  return WorldWeatherTypeToString(value);
}

bool UWorldAtmosphere::WeatherTypeFromString(const std::string &value,
                                             WeatherType &out)
{
  const std::string normalized = NormalizeToken(value);
  if (normalized == "clear")
  {
    out = WeatherType::Clear;
    return true;
  }
  if (normalized == "cloudy")
  {
    out = WeatherType::Cloudy;
    return true;
  }
  if (normalized == "rain")
  {
    out = WeatherType::Rain;
    return true;
  }
  if (normalized == "storm")
  {
    out = WeatherType::Storm;
    return true;
  }
  if (normalized == "snow")
  {
    out = WeatherType::Snow;
    return true;
  }
  return false;
}

void UWorldAtmosphere::SetTimeOfDayNormalized(float value)
{
  State.TimeOfDayNormalized = Wrap01(value);
  UpdateCelestialLightingFactors();
}

void UWorldAtmosphere::UpdateCelestialLightingFactors()
{
  EnsureDefaultCelestialBodies();
  const double totalDays = static_cast<double>(State.DayCount) +
                           static_cast<double>(State.TimeOfDayNormalized);
  float sunDay = 0.0f;
  float moonNight = 0.0f;
  const float sunTopEdge = std::max(0.25f, GetCelestialHorizonFade());
  for (CelestialBodyVisual &body : State.CelestialBodies)
  {
    if (body.Id.empty())
    {
      body.Id = body.Type == WorldCelestialBodyType::Moon ? "moon_auto" : "sun_auto";
    }
    body.DirectionWorld = ComputeCelestialDirection(body, totalDays);
    const float elev = body.DirectionWorld.y;
    const float aboveHorizon =
        body.Type == WorldCelestialBodyType::Sun
            ? Smoothstep(-0.10f, sunTopEdge, elev)
            : Smoothstep(0.0f, GetCelestialHorizonFade(), elev);
    const float lit = aboveHorizon * std::max(body.Intensity, 0.0f);
    if (body.Type == WorldCelestialBodyType::Sun)
    {
      sunDay = std::max(sunDay, lit);
    }
    else
    {
      moonNight = std::max(moonNight, lit);
    }
  }
  State.DayNightFactor = Clamp01(sunDay);
  State.MoonNightFactor = Clamp01(moonNight);
  const float night = 1.0f - State.DayNightFactor;
  // Cloud occlusion belongs to the cloud compositing pass. Keep the stellar
  // sphere's illumination independent from the weather at the camera.
  const float autoStarVisibility = Clamp01(night);
  State.StarVisibility = State.StarVisibilityOverride >= 0.0f
                             ? Clamp01(State.StarVisibilityOverride)
                             : autoStarVisibility;

  const CelestialBodyVisual *primarySun = nullptr;
  for (const CelestialBodyVisual &body : State.CelestialBodies)
  {
    if (body.Type == WorldCelestialBodyType::Sun)
    {
      primarySun = &body;
      break;
    }
  }
  if (primarySun != nullptr)
  {
    State.StarOrbitInclinationDeg = primarySun->OrbitInclinationDeg;
    State.StarOrbitLongitudeDeg = primarySun->OrbitLongitudeDeg;
  }
  State.StarOrbitPeriodDays = kStarOrbitPeriodDays;
  State.StarOrbitPhase = kStarOrbitPhase;
  const glm::mat3 starFrame = BuildCelestialFrameRotation(
      State.StarOrbitPeriodDays, State.StarOrbitPhase,
      State.StarOrbitInclinationDeg, State.StarOrbitLongitudeDeg, totalDays);
  State.StarCelestialInv = glm::transpose(starFrame);
}

void UWorldAtmosphere::AddTimeOfDayNormalized(float delta)
{
  if (!std::isfinite(delta))
  {
    return;
  }
  const double sum =
      static_cast<double>(State.TimeOfDayNormalized) + static_cast<double>(delta);
  const double dayDelta = std::floor(sum);
  if (dayDelta > 0.0)
  {
    State.DayCount += static_cast<uint64_t>(dayDelta);
  }
  else if (dayDelta < 0.0)
  {
    const uint64_t sub = static_cast<uint64_t>(-dayDelta);
    State.DayCount = State.DayCount > sub ? (State.DayCount - sub) : 0;
  }
  SetTimeOfDayNormalized(static_cast<float>(sum - dayDelta));
}

void UWorldAtmosphere::SetDayLengthMinutes(float minutes)
{
  State.DayLengthMinutes = std::max(kMinDayLengthMinutes, minutes);
}

void UWorldAtmosphere::SetWeather(WeatherType weather, float transitionSeconds)
{
  SetWeatherInternal(weather, transitionSeconds, true);
}

void UWorldAtmosphere::SetWeatherInternal(WeatherType weather,
                                          float transitionSeconds,
                                          bool manualOverride)
{
  if (manualOverride)
  {
    Config.WeatherRuntime.ManualOverride = true;
  }
  if (weather == WeatherType::Clear)
  {
    State.CloudCoverageOverride = -1.0f;
  }
  State.TargetWeather = weather;
  State.WeatherTransitionDurationSec = std::max(0.0f, transitionSeconds);
  State.WeatherTransitionSec = 0.0f;
  if (State.Weather == weather || State.WeatherTransitionDurationSec <= 0.01f)
  {
    State.Weather = weather;
    State.TargetWeather = weather;
    State.WeatherTransitionSec = State.WeatherTransitionDurationSec;
  }
}

void UWorldAtmosphere::SetWeatherByName(const std::string &name,
                                        float transitionSeconds)
{
  WeatherType weather = WeatherType::Clear;
  if (WeatherTypeFromString(name, weather))
  {
    SetWeather(weather, transitionSeconds);
  }
}

std::string UWorldAtmosphere::GetWeatherName() const
{
  return WeatherTypeToString(State.Weather);
}

bool UWorldAtmosphere::IsNightTime() const
{
  // 1.0 = full day, 0.0 = deep night.
  return State.DayNightFactor < 0.5f;
}

void UWorldAtmosphere::ApplyCelestialBodiesFromConfig()
{
  if (Config.CelestialBodies.empty())
  {
    EnsureDefaultCelestialBodies();
    SyncDefaultCelestialBodiesToConfig();
    return;
  }
  State.CelestialBodies.clear();
  for (const EnvironmentCelestialBodySpec &spec : Config.CelestialBodies)
  {
    CelestialBodyVisual body;
    body.Id = spec.Id;
    const std::string type = NormalizeToken(spec.Type);
    body.Type =
        type == "moon" ? WorldCelestialBodyType::Moon : WorldCelestialBodyType::Sun;
    body.Color = spec.Color;
    body.Intensity = spec.Intensity;
    body.AngularSizeDeg = spec.AngularSizeDeg;
    body.OrbitInclinationDeg = spec.OrbitInclinationDeg;
    body.OrbitPeriodDays = spec.OrbitPeriodDays;
    body.OrbitPhase = spec.OrbitPhase;
    body.OrbitLongitudeDeg = spec.OrbitLongitudeDeg;
    State.CelestialBodies.push_back(body);
  }
  RefreshSkyVisualStateForRender();
}

void UWorldAtmosphere::SyncDefaultCelestialBodiesToConfig()
{
  Config.CelestialBodies.clear();
  for (const CelestialBodyVisual &body : State.CelestialBodies)
  {
    EnvironmentCelestialBodySpec spec;
    spec.Id = body.Id;
    spec.Type = body.Type == WorldCelestialBodyType::Moon ? "moon" : "sun";
    spec.Color = body.Color;
    spec.Intensity = body.Intensity;
    spec.AngularSizeDeg = body.AngularSizeDeg;
    spec.OrbitInclinationDeg = body.OrbitInclinationDeg;
    spec.OrbitPeriodDays = body.OrbitPeriodDays;
    spec.OrbitPhase = body.OrbitPhase;
    spec.OrbitLongitudeDeg = body.OrbitLongitudeDeg;
    Config.CelestialBodies.push_back(spec);
  }
}

void UWorldAtmosphere::ApplyConfig(UWorld &world,
                                   const EnvironmentConfig &config,
                                   bool resetWeatherRuntime)
{
  Config = config;
  Config.Validate();
  SetTimeOfDayNormalized(Config.TimeOfDay);
  SetDayLengthMinutes(Config.DayLengthMinutes);
  world.SetLightingMinAmbient(Config.MinAmbient);
  ApplyCelestialBodiesFromConfig();
  if (resetWeatherRuntime)
  {
    WeatherAutoRuntime runtime;
    runtime.Enabled = Config.WeatherAuto.AutoChange;
    Config.WeatherRuntime = runtime;
  }
}

float UWorldAtmosphere::GetCelestialHorizonFade() const
{
  return Config.CelestialHorizonFade;
}

void UWorldAtmosphere::SetWeatherAutoEnabled(bool enabled)
{
  Config.WeatherRuntime.Enabled = enabled;
  Config.WeatherAuto.AutoChange = enabled;
  if (enabled)
  {
    Config.WeatherRuntime.ManualOverride = false;
    Config.WeatherRuntime.EpisodeRemainingSec = 0.0f;
  }
}

bool UWorldAtmosphere::IsWeatherAutoEnabled() const
{
  return Config.WeatherAuto.AutoChange && Config.WeatherRuntime.Enabled;
}

bool UWorldAtmosphere::HasRegionalWeather() const
{
  return IsWeatherAutoEnabled() && !Config.WeatherRuntime.ManualOverride;
}

void UWorldAtmosphere::ClearWeatherManualOverride()
{
  Config.WeatherRuntime.ManualOverride = false;
  Config.WeatherRuntime.EpisodeRemainingSec = 0.0f;
}

std::string UWorldAtmosphere::GetWeatherAutoStatusText() const
{
  const WeatherAutoSettings &settings = Config.WeatherAuto;
  const WeatherAutoRuntime &runtime = Config.WeatherRuntime;
  std::string mode = "none";
  if (runtime.EpisodeMode == WeatherAutoEpisodeMode::Dry)
  {
    mode = "dry";
  }
  else if (runtime.EpisodeMode == WeatherAutoEpisodeMode::Precip)
  {
    mode = "precip";
  }
  return "auto=" + std::string(IsWeatherAutoEnabled() ? "on" : "off") +
         " manual=" + (runtime.ManualOverride ? "yes" : "no") +
         " dry/precip=" + std::to_string(settings.DryFraction).substr(0, 4) +
         "/" + std::to_string(settings.PrecipFraction).substr(0, 4) +
         " episode=" + mode + " remaining=" +
         std::to_string(runtime.EpisodeRemainingSec).substr(0, 5) + "s" +
         " weather=" + GetWeatherName();
}

void UWorldAtmosphere::EnsureDefaultCelestialBodies()
{
  if (!State.CelestialBodies.empty())
  {
    return;
  }
  CelestialBodyVisual sunMain;
  sunMain.Id = "sun_main";
  sunMain.Type = WorldCelestialBodyType::Sun;
  sunMain.Color = glm::vec3(1.0f, 0.94f, 0.82f);
  sunMain.Intensity = 1.0f;
  sunMain.AngularSizeDeg = 5.0f;
  sunMain.OrbitInclinationDeg = 23.0f;
  sunMain.OrbitPeriodDays = 1.0f;
  sunMain.OrbitPhase = 0.0f;
  sunMain.OrbitLongitudeDeg = 0.0f;

  CelestialBodyVisual moonMain;
  moonMain.Id = "moon_main";
  moonMain.Type = WorldCelestialBodyType::Moon;
  moonMain.Color = glm::vec3(0.72f, 0.78f, 0.9f);
  moonMain.Intensity = 0.35f;
  moonMain.AngularSizeDeg = 4.2f;
  moonMain.OrbitInclinationDeg = 18.0f;
  moonMain.OrbitPeriodDays = 1.0f;
  moonMain.OrbitPhase = 0.5f;
  moonMain.OrbitLongitudeDeg = 8.0f;

  State.CelestialBodies = {sunMain, moonMain};
  RefreshSkyVisualStateForRender();
}

void UWorldAtmosphere::RefreshSkyVisualStateForRender()
{
  UpdateCelestialLightingFactors();
  if (State.CloudCoverageOverride >= 0.0f)
  {
    State.CloudCoverage = Clamp01(State.CloudCoverageOverride);
  }
}

void UWorldAtmosphere::SetStarVisibility(float value)
{
  State.StarVisibilityOverride = Clamp01(value);
  State.StarVisibility = State.StarVisibilityOverride;
}

void UWorldAtmosphere::ResetCelestialBodies()
{
  State.CelestialBodies.clear();
  EnsureDefaultCelestialBodies();
}

void UWorldAtmosphere::SetCloudCoverage(float value)
{
  State.CloudCoverageOverride = Clamp01(value);
  State.CloudCoverage = State.CloudCoverageOverride;
}

void UWorldAtmosphere::AdvanceWeatherTransition(float dtSeconds)
{
  const bool transitioning = State.Weather != State.TargetWeather;
  if (transitioning && State.WeatherTransitionDurationSec > 0.01f)
  {
    State.WeatherTransitionSec += dtSeconds;
    const float alpha =
        Clamp01(State.WeatherTransitionSec / State.WeatherTransitionDurationSec);
    if (alpha >= 1.0f)
    {
      State.Weather = State.TargetWeather;
      State.WeatherTransitionSec = State.WeatherTransitionDurationSec;
    }
    const float fromCloud = WeatherToCloudiness(State.Weather);
    const float toCloud = WeatherToCloudiness(State.TargetWeather);
    const float fromPrecip = WeatherToPrecip(State.Weather);
    const float toPrecip = WeatherToPrecip(State.TargetWeather);
    const float fromFog = WeatherToFog(State.Weather);
    const float toFog = WeatherToFog(State.TargetWeather);
    const float fromWind = WeatherToWind(State.Weather);
    const float toWind = WeatherToWind(State.TargetWeather);

    State.Cloudiness = fromCloud + (toCloud - fromCloud) * alpha;
    State.PrecipitationIntensity =
        fromPrecip + (toPrecip - fromPrecip) * alpha;
    State.WeatherFogMultiplier = fromFog + (toFog - fromFog) * alpha;
    State.WindStrength = fromWind + (toWind - fromWind) * alpha;
  }
  else
  {
    State.Weather = State.TargetWeather;
    State.Cloudiness = WeatherToCloudiness(State.Weather);
    State.PrecipitationIntensity = WeatherToPrecip(State.Weather);
    State.WeatherFogMultiplier = WeatherToFog(State.Weather);
    State.WindStrength = WeatherToWind(State.Weather);
  }

  State.WeatherSkyAttenuation =
      std::clamp(1.0f - State.Cloudiness * 0.28f, 0.65f, 1.0f);

  const bool precipActive =
      State.PrecipitationIntensity > 0.05f &&
      (State.Weather == WeatherType::Rain ||
       State.TargetWeather == WeatherType::Rain ||
       State.Weather == WeatherType::Storm ||
       State.TargetWeather == WeatherType::Storm ||
       State.Weather == WeatherType::Snow ||
       State.TargetWeather == WeatherType::Snow);
  const float targetWetness =
      precipActive ? State.PrecipitationIntensity * 0.85f : 0.0f;
  const float wetLerp =
      std::clamp(dtSeconds * (precipActive ? 0.35f : 0.12f), 0.0f, 1.0f);
  State.SurfaceWetness += (targetWetness - State.SurfaceWetness) * wetLerp;
  const float autoCloudCoverage =
      std::clamp(State.Cloudiness * 0.9f + targetWetness * 0.25f, 0.0f, 1.0f);
  State.CloudCoverage = State.CloudCoverageOverride >= 0.0f
                            ? Clamp01(State.CloudCoverageOverride)
                            : autoCloudCoverage;
}

void UWorldAtmosphere::SyncRegionalWeather(UWorld &world, float dtSeconds)
{
  WeatherAutoRuntime &weatherRuntime = Config.WeatherRuntime;
  const bool weatherAutoEnabled = IsWeatherAutoEnabled();
  if (weatherAutoEnabled)
  {
    weatherRuntime.FieldAlgorithmVersion =
        UWeatherFrontField::kAlgorithmVersion;
    WeatherFrontField.SetSeed(world.GetWorldSeed());
    WeatherFrontField.SetSimulationTimeSec(
        weatherRuntime.FieldSimulationTimeSec);
    WeatherFrontField.Tick(dtSeconds);
    weatherRuntime.FieldSimulationTimeSec =
        WeatherFrontField.GetSimulationTimeSec();
  }
  if (weatherAutoEnabled && !weatherRuntime.ManualOverride)
  {
    weatherRuntime.EpisodeMode = WeatherAutoEpisodeMode::None;
    weatherRuntime.EpisodeRemainingSec = 0.0f;

    glm::vec3 samplePosition = world.GetSpawnPoint();
    if (const UCreature *controlled = world.GetControlledCreature())
    {
      samplePosition = controlled->GetBodyOrigin();
    }
    const WeatherSample localWeather = SampleWeatherAt(world, samplePosition);
    State.Cloudiness = localWeather.CloudCoverage;
    State.CloudCoverage = localWeather.CloudCoverage;
    State.PrecipitationIntensity = localWeather.PrecipitationIntensity;
    State.WindStrength = localWeather.WindStrength;
    State.WindDirection = localWeather.WindDirection;
    State.WeatherFogMultiplier = localWeather.FogFactor;
    State.WeatherSkyAttenuation = localWeather.SkyLightAttenuation;
    const float wetnessLerp = std::clamp(dtSeconds * 0.25f, 0.0f, 1.0f);
    State.SurfaceWetness +=
        (localWeather.SurfaceWetness - State.SurfaceWetness) * wetnessLerp;
    if (localWeather.PrecipitationIntensity <= 0.05f)
    {
      State.Weather = localWeather.CloudCoverage >= 0.45f
                          ? WeatherType::Cloudy
                          : WeatherType::Clear;
    }
    else if (localWeather.SnowFraction >= 0.5f)
    {
      State.Weather = WeatherType::Snow;
    }
    else
    {
      State.Weather = localWeather.PrecipitationIntensity >= 0.72f
                          ? WeatherType::Storm
                          : WeatherType::Rain;
    }
    State.TargetWeather = State.Weather;
  }
  else
  {
    UWeatherAutoController::Tick(world, dtSeconds);
  }
}

void UWorldAtmosphere::UpdateActiveColumnChunkWeather(UWorld &world)
{
  const double weatherTime = Config.WeatherRuntime.WeatherSimulationTimeSec;
  if (weatherTime - LastChunkWeatherUpdateSec < 1.0)
  {
    return;
  }
  glm::vec3 samplePosition = world.GetSpawnPoint();
  if (const UCreature *controlled = world.GetControlledCreature())
  {
    samplePosition = controlled->GetBodyOrigin();
  }
  const WeatherSample weather = SampleWeatherAt(world, samplePosition);
  const glm::ivec3 column = UChunkManager::WorldToChunk(
      glm::ivec3(static_cast<int>(std::floor(samplePosition.x)), 0,
                 static_cast<int>(std::floor(samplePosition.z))));
  const WorldVerticalProfile &vertical =
      world.GetBlockWorld().GetVerticalProfile();
  const int minChunkY =
      UChunkManager::WorldToChunk(glm::ivec3(0, vertical.MinY, 0)).y;
  const int maxChunkY =
      UChunkManager::WorldToChunk(glm::ivec3(0, vertical.MaxY, 0)).y;
  UChunkManager &chunks = world.GetBlockWorld().GetChunkManager();
  for (int cy = minChunkY; cy <= maxChunkY; ++cy)
  {
    UChunk *chunk = chunks.GetChunk(glm::ivec3(column.x, cy, column.z));
    if (!chunk)
    {
      continue;
    }
    const double elapsed =
        std::max(0.0, weatherTime - chunk->GetWeatherLastUpdateSec());
    const float timeConstant =
        weather.SurfaceWetness > chunk->GetSurfaceWetness() ? 3.0f : 8.0f;
    const float blend = static_cast<float>(
        1.0 - std::exp(-elapsed / static_cast<double>(timeConstant)));
    const float wetness =
        chunk->GetSurfaceWetness() +
        (weather.SurfaceWetness - chunk->GetSurfaceWetness()) *
            std::clamp(blend, 0.0f, 1.0f);
    chunk->SetWeatherState(wetness, weatherTime);
  }
  LastChunkWeatherUpdateSec = weatherTime;
}

void UWorldAtmosphere::Tick(UWorld &world, float dtSeconds)
{
  if (dtSeconds <= 0.0f || !std::isfinite(dtSeconds))
  {
    return;
  }
  Config.WeatherRuntime.WeatherSimulationTimeSec +=
      static_cast<double>(dtSeconds);

  // Harness/diagnostics: pin time of day (0..1) so captured frames are comparable.
  {
    static const char *const fixedTimeEnv = std::getenv("CUBA_FIXED_TIME");
    if (fixedTimeEnv && !FixedTimeApplied)
    {
      SetTimeOfDayNormalized(std::strtof(fixedTimeEnv, nullptr));
      SetTimeFrozen(true);
      FixedTimeApplied = true;
    }
  }

  if (!State.TimeFrozen)
  {
    const float cycleSeconds =
        std::max(kMinDayLengthMinutes, State.DayLengthMinutes) *
        kSecondsPerMinute;
    AddTimeOfDayNormalized(dtSeconds / std::max(1.0f, cycleSeconds));
  }

  AdvanceWeatherTransition(dtSeconds);
  EnsureDefaultCelestialBodies();
  UpdateCelestialLightingFactors();
  SyncRegionalWeather(world, dtSeconds);
  UpdateActiveColumnChunkWeather(world);
}

std::string UWorldAtmosphere::DominantBiomeIdAt(const UWorld &world,
                                                const glm::vec3 &position) const
{
  const BiomeEnvironmentSample sample =
      SampleBiomeEnvironmentAt(world, position);
  return BiomeIdToString(DominantBiome(sample.BiomeWeights));
}

void UWorldAtmosphere::ClearBiomeSampleCache() const
{
  CachedBiomeSampleValid = false;
  BiomeSampleCache.clear();
}

BiomeEnvironmentSample
UWorldAtmosphere::SampleBiomeEnvironmentAt(const UWorld &world,
                                           const glm::vec3 &position) const
{
  const int worldX = static_cast<int>(std::floor(position.x));
  const int worldZ = static_cast<int>(std::floor(position.z));
  const std::shared_ptr<const WorldGenPack> pack = UWorldGenPack::GetSnapshot();
  if (BiomeCachePackSnapshot != pack.get())
  {
    BiomeSampleCache.clear();
    BiomeCachePackSnapshot = pack.get();
    CachedBiomeSampleValid = false;
  }
  const uint64_t cacheKey =
      (static_cast<uint64_t>(static_cast<uint32_t>(worldX)) << 32) |
      static_cast<uint32_t>(worldZ);
  const auto cached = BiomeSampleCache.find(cacheKey);
  if (cached != BiomeSampleCache.end())
  {
    CachedBiomeColumn = glm::ivec2(worldX, worldZ);
    CachedBiomeSample = cached->second;
    CachedBiomeSampleAge = 0;
    CachedBiomeSampleValid = true;
    return cached->second;
  }
  if (CachedBiomeSampleValid &&
      CachedBiomeColumn == glm::ivec2(worldX, worldZ) &&
      ++CachedBiomeSampleAge < 60)
  {
    return CachedBiomeSample;
  }
  CachedBiomeSampleAge = 0;
  BiomeEnvironmentSample result;
  result.SurfaceHeight = static_cast<int>(std::floor(position.y));
  if (const std::optional<int> surface = world.FindHighestSolidY(worldX, worldZ))
  {
    result.SurfaceHeight = *surface;
  }

  const ProceduralSettings &procedural = world.GetProceduralSettings();
  const ClimateSample climate = SampleClimate(worldX, worldZ, procedural.Seed);
  result.Temperature = climate.temperature;
  result.Moisture = climate.moisture;

  if (pack && pack->BiomeMode == WorldGenBiomeMode::Image)
  {
    const BiomeId biome = UWorldGenPack::BiomeAtImage(*pack, worldX, worldZ);
    result.BiomeWeights.SetWeight(BiomeHandleForId(biome), 1.0f);
  }
  else
  {
    UBiomeSampler sampler(procedural.Seed, procedural.Tuning,
                          procedural.WorldGenProfileVersion);
    result.BiomeWeights = sampler.WeightsAt(
        worldX, worldZ, result.SurfaceHeight, procedural.SeaLevel,
        procedural.MaxHeight);
  }
  result.BiomeWeights.Normalize();

  float totalWeight = 0.0f;
  float temperatureOffset = 0.0f;
  float precipitationMultiplier = 0.0f;
  float windExposure = 0.0f;
  for (const BiomeBlendEntry &entry : result.BiomeWeights.entries)
  {
    if (entry.weight <= 0.0f)
    {
      continue;
    }
    const BiomeKey *key = pack && pack->BiomeRegistry
                              ? pack->BiomeRegistry->Key(entry.biome)
                              : nullptr;
    const std::string biomeKey = key ? *key : BiomeKeyForHandle(entry.biome);
    BiomeWeatherProfile profile;
    if (pack)
    {
      const auto definition = pack->Biomes.find(biomeKey);
      if (definition != pack->Biomes.end() &&
          definition->second.Weather.Defined)
      {
        profile = definition->second.Weather;
      }
    }
    if (!profile.Defined)
    {
      if (biomeKey == "desert")
      {
        profile = {0.14f, 0.12f, 1.25f, true};
      }
      else if (biomeKey == "savanna")
      {
        profile = {0.08f, 0.38f, 1.15f, true};
      }
      else if (biomeKey == "tundra" || biomeKey == "cold_steppe" ||
               biomeKey == "snowy_slopes" || biomeKey == "jagged_peaks")
      {
        profile = {-0.16f, 0.9f, 1.1f, true};
      }
      else if (biomeKey == "forest" || biomeKey == "lush_caves")
      {
        profile = {0.0f, 1.15f, 0.8f, true};
      }
      else if (biomeKey == "ocean")
      {
        profile = {0.0f, 1.1f, 1.2f, true};
      }
    }
    temperatureOffset += profile.TemperatureOffset * entry.weight;
    precipitationMultiplier += profile.PrecipitationMultiplier * entry.weight;
    windExposure += profile.WindExposure * entry.weight;
    totalWeight += entry.weight;
  }
  if (totalWeight > 0.0f)
  {
    result.Temperature =
        std::clamp(result.Temperature + temperatureOffset, 0.0f, 1.0f);
    result.PrecipitationMultiplier = precipitationMultiplier / totalWeight;
    result.WindExposure = windExposure / totalWeight;
  }
  CachedBiomeColumn = glm::ivec2(worldX, worldZ);
  CachedBiomeSample = result;
  CachedBiomeSampleValid = true;
  if (BiomeSampleCache.size() >= 8192)
  {
    BiomeSampleCache.erase(BiomeSampleCache.begin());
  }
  BiomeSampleCache.emplace(cacheKey, result);
  return result;
}

WeatherSample UWorldAtmosphere::SampleWeatherAt(const UWorld &world,
                                                const glm::vec3 &position) const
{
  const WeatherAutoRuntime &runtime = Config.WeatherRuntime;
  if (IsWeatherAutoEnabled() && !runtime.ManualOverride)
  {
    UWeatherFrontField field(world.GetWorldSeed());
    field.SetSimulationTimeSec(runtime.FieldSimulationTimeSec);
    const BiomeEnvironmentSample biome =
        SampleBiomeEnvironmentAt(world, position);
    const PackClimateConfig *climate = nullptr;
    const std::shared_ptr<const WorldGenPack> pack =
        UWorldGenPack::GetSnapshot();
    if (pack)
    {
      climate = &pack->Climate;
    }
    const float lapse = climate ? climate->TemperatureLapsePerBlock : 0.00135f;
    const WeatherAutoSettings &autoSettings = Config.WeatherAuto;
    WeatherSample result = field.SampleAt(
        position, biome,
        static_cast<float>(world.GetProceduralSettings().SeaLevel), lapse,
        autoSettings.PrecipFraction, autoSettings.PrecipHeavyFraction,
        autoSettings.MinPrecipMinutes, autoSettings.MinDryMinutes,
        autoSettings.EpisodeMinMinutes, autoSettings.EpisodeMaxMinutes,
        autoSettings.TransitionSeconds);
    if (State.CloudCoverageOverride >= 0.0f)
    {
      result.CloudCoverage = Clamp01(State.CloudCoverageOverride);
      result.SkyLightAttenuation =
          std::clamp(1.0f - result.CloudCoverage * 0.28f -
                         result.PrecipitationIntensity * 0.12f,
                     0.55f, 1.0f);
    }
    return result;
  }

  WeatherSample result;
  result.CloudCoverage = State.CloudCoverage;
  result.PrecipitationIntensity = State.PrecipitationIntensity;
  result.SnowFraction = State.Weather == WeatherType::Snow ||
                                State.TargetWeather == WeatherType::Snow
                            ? 1.0f
                            : 0.0f;
  result.WindDirection = State.WindDirection;
  result.WindStrength = State.WindStrength;
  result.FogFactor = State.WeatherFogMultiplier;
  result.SkyLightAttenuation = State.WeatherSkyAttenuation;
  result.SurfaceWetness = State.SurfaceWetness;
  return result;
}

double UWorldAtmosphere::GetWeatherSimulationTimeSec() const
{
  return Config.WeatherRuntime.WeatherSimulationTimeSec;
}

void UWorldAtmosphere::UpdateChunkWeatherState(UWorld &world,
                                               glm::ivec3 chunkCoord,
                                               const WeatherSample &weather)
{
  const double weatherTime = GetWeatherSimulationTimeSec();
  if (!std::isfinite(weatherTime) || weatherTime < 1.0)
  {
    return;
  }
  UChunk *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(chunkCoord);
  if (!chunk)
  {
    return;
  }
  const double elapsed =
      std::max(0.0, weatherTime - chunk->GetWeatherLastUpdateSec());
  if (elapsed < 1.0)
  {
    return;
  }
  const float targetWetness = std::clamp(weather.SurfaceWetness, 0.0f, 1.0f);
  const float timeConstant =
      targetWetness > chunk->GetSurfaceWetness() ? 3.0f : 8.0f;
  const float blend = static_cast<float>(
      1.0 - std::exp(-elapsed / static_cast<double>(timeConstant)));
  const float wetness =
      chunk->GetSurfaceWetness() +
      (targetWetness - chunk->GetSurfaceWetness()) *
          std::clamp(blend, 0.0f, 1.0f);
  chunk->SetWeatherState(wetness, weatherTime);
}

WeatherCoverageFieldRequest
UWorldAtmosphere::MakeWeatherCoverageFieldRequest(uint32_t worldSeed) const
{
  WeatherCoverageFieldRequest request;
  request.seed = worldSeed;
  request.simulation_time_sec = Config.WeatherRuntime.FieldSimulationTimeSec;
  if (State.CloudCoverageOverride >= 0.0f)
  {
    request.uniform = true;
    request.uniform_value = static_cast<uint8_t>(std::clamp(
        std::lround(Clamp01(State.CloudCoverageOverride) * 255.0f), 0l, 255l));
  }
  else if (!IsWeatherAutoEnabled() || Config.WeatherRuntime.ManualOverride)
  {
    request.uniform = true;
    request.uniform_value = static_cast<uint8_t>(
        std::clamp(std::lround(State.CloudCoverage * 255.0f), 0l, 255l));
  }
  return request;
}

void UWorldAtmosphere::BuildWeatherCoverageField(
    uint32_t worldSeed, const glm::vec2 &center, float worldSize,
    int resolution, std::vector<uint8_t> &outPixels) const
{
  ComputeWeatherCoverageField(MakeWeatherCoverageFieldRequest(worldSeed),
                              center, worldSize, resolution, outPixels);
}

void ComputeWeatherCoverageField(const WeatherCoverageFieldRequest &request,
                                 const glm::vec2 &center, float worldSize,
                                 int resolution,
                                 std::vector<uint8_t> &outPixels)
{
  if (resolution <= 0 || !std::isfinite(worldSize) || worldSize <= 0.0f)
  {
    outPixels.clear();
    return;
  }
  outPixels.resize(static_cast<size_t>(resolution) * resolution);
  if (request.uniform)
  {
    std::fill(outPixels.begin(), outPixels.end(), request.uniform_value);
    return;
  }
  UWeatherFrontField field(request.seed);
  field.SetSimulationTimeSec(request.simulation_time_sec);
  const float step = worldSize / static_cast<float>(resolution);
  const float half = worldSize * 0.5f;
  for (int y = 0; y < resolution; ++y)
  {
    for (int x = 0; x < resolution; ++x)
    {
      const glm::vec2 worldXz =
          center + glm::vec2((static_cast<float>(x) + 0.5f) * step - half,
                             (static_cast<float>(y) + 0.5f) * step - half);
      const float coverage = field.SampleCloudCoverageAt(worldXz);
      outPixels[static_cast<size_t>(y) * resolution + x] = static_cast<uint8_t>(
          std::clamp(std::lround(coverage * 255.0f), 0l, 255l));
    }
  }
}

std::string UWorld::WeatherTypeToString(WeatherType value)
{
  return UWorldAtmosphere::WeatherTypeToString(value);
}

bool UWorld::WeatherTypeFromString(const std::string &value, WeatherType &out)
{
  return UWorldAtmosphere::WeatherTypeFromString(value, out);
}

void UWorld::SetTimeOfDayNormalized(float value)
{
  Atmosphere.SetTimeOfDayNormalized(value);
}

void UWorld::UpdateCelestialLightingFactors()
{
  Atmosphere.UpdateCelestialLightingFactors();
}

void UWorld::AddTimeOfDayNormalized(float delta)
{
  Atmosphere.AddTimeOfDayNormalized(delta);
}

void UWorld::SetDayLengthMinutes(float minutes)
{
  Atmosphere.SetDayLengthMinutes(minutes);
}

void UWorld::SetWeather(WeatherType weather, float transitionSeconds)
{
  Atmosphere.SetWeather(weather, transitionSeconds);
}

void UWorld::SetWeatherInternal(WeatherType weather, float transitionSeconds,
                                bool manualOverride)
{
  Atmosphere.SetWeatherInternal(weather, transitionSeconds, manualOverride);
}

void UWorld::SetWeatherByName(const std::string &name, float transitionSeconds)
{
  Atmosphere.SetWeatherByName(name, transitionSeconds);
}

std::string UWorld::GetWeatherName() const { return Atmosphere.GetWeatherName(); }

void UWorld::ApplyEnvironmentConfig(const EnvironmentConfig &config,
                                    bool resetWeatherRuntime)
{
  Atmosphere.ApplyConfig(*this, config, resetWeatherRuntime);
}

float UWorld::GetCelestialHorizonFade() const
{
  return Atmosphere.GetCelestialHorizonFade();
}

void UWorld::SetWeatherAutoEnabled(bool enabled)
{
  Atmosphere.SetWeatherAutoEnabled(enabled);
}

bool UWorld::IsWeatherAutoEnabled() const
{
  return Atmosphere.IsWeatherAutoEnabled();
}

bool UWorld::HasRegionalWeather() const { return Atmosphere.HasRegionalWeather(); }

void UWorld::ClearWeatherManualOverride()
{
  Atmosphere.ClearWeatherManualOverride();
}

std::string UWorld::GetWeatherAutoStatusText() const
{
  return Atmosphere.GetWeatherAutoStatusText();
}

void UWorld::EnsureDefaultCelestialBodies()
{
  Atmosphere.EnsureDefaultCelestialBodies();
}

void UWorld::RefreshSkyVisualStateForRender()
{
  Atmosphere.RefreshSkyVisualStateForRender();
}

void UWorld::SetStarVisibility(float value)
{
  Atmosphere.SetStarVisibility(value);
}

void UWorld::ResetCelestialBodies() { Atmosphere.ResetCelestialBodies(); }

void UWorld::SetCloudCoverage(float value)
{
  Atmosphere.SetCloudCoverage(value);
}

void UWorld::TickEnvironment(float dtSeconds)
{
  Atmosphere.Tick(*this, dtSeconds);
}

std::string UWorld::DominantBiomeIdAt(const glm::vec3 &position) const
{
  return Atmosphere.DominantBiomeIdAt(*this, position);
}

UWorld::CaveBiomeIds UWorld::CaveBiomeAt(const glm::vec3 &position) const
{
  const int surface = SampleBiomeEnvironmentAt(position).SurfaceHeight;
  if (position.y > static_cast<float>(surface - 5))
  {
    return {};
  }
  const auto &settings = GetProceduralSettings();
  const UBiomeSampler sampler(settings.Seed, settings.Tuning,
                              settings.WorldGenProfileVersion);
  const glm::ivec3 cell(glm::floor(position));
  return {sampler.At3DKey(cell.x, cell.y, cell.z, surface, settings.SeaLevel,
                          settings.MaxHeight),
          BiomeIdToString(sampler.At3D(cell.x, cell.y, cell.z, surface,
                                       settings.SeaLevel, settings.MaxHeight))};
}

bool UWorld::IsNightTime() const { return Atmosphere.IsNightTime(); }

BiomeEnvironmentSample
UWorld::SampleBiomeEnvironmentAt(const glm::vec3 &position) const
{
  return Atmosphere.SampleBiomeEnvironmentAt(*this, position);
}

WeatherSample UWorld::SampleWeatherAt(const glm::vec3 &position) const
{
  return Atmosphere.SampleWeatherAt(*this, position);
}

double UWorld::GetWeatherSimulationTimeSec() const
{
  return Atmosphere.GetWeatherSimulationTimeSec();
}

void UWorld::UpdateChunkWeatherState(glm::ivec3 chunkCoord,
                                     const WeatherSample &weather)
{
  Atmosphere.UpdateChunkWeatherState(*this, chunkCoord, weather);
}

UWorld::WeatherCoverageFieldRequest
UWorld::MakeWeatherCoverageFieldRequest() const
{
  return Atmosphere.MakeWeatherCoverageFieldRequest(WorldSeed);
}

void UWorld::ComputeWeatherCoverageField(
    const WeatherCoverageFieldRequest &request, const glm::vec2 &center,
    float worldSize, int resolution, std::vector<uint8_t> &outPixels)
{
  cutum::ComputeWeatherCoverageField(request, center, worldSize, resolution,
                                     outPixels);
}

void UWorld::BuildWeatherCoverageField(const glm::vec2 &center, float worldSize,
                                       int resolution,
                                       std::vector<uint8_t> &outPixels) const
{
  Atmosphere.BuildWeatherCoverageField(WorldSeed, center, worldSize, resolution,
                                       outPixels);
}

} // namespace cutum
