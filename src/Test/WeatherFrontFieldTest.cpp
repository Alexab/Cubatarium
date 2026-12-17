#include "World/Environment/WeatherField.h"

#include "Render/Engine/SkyCoverageField.h"
#include <atomic>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <iostream>

static void Expect(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "weather_front_field_test: " << message << std::endl;
    std::exit(1);
  }
}

namespace
{
struct FieldRequest
{
  uint32_t seed;
  bool uniform{};
  uint8_t uniform_value{};
};

void CheckSkyWorker(int transition)
{
  using namespace cutum;
  SkyCoverageField field;
  std::promise<void> release, started;
  auto gate = release.get_future().share();
  auto ready = started.get_future();
  std::atomic<int> calls{0};
  const auto compute = [&](FieldRequest request, glm::vec2 center, float width,
                           int resolution, SkyCoverageField::Pixels &out)
  {
    if (++calls == 2)
    {
      started.set_value();
      gate.wait();
    }
    out.resize(size_t(resolution) * resolution);
    UWeatherFrontField weather(request.seed);
    const auto value = request.uniform ? request.uniform_value :
        static_cast<uint8_t>(weather.SampleCloudCoverageAt(center) * 255.f);
    std::fill(out.begin(),out.end(),value);
    Expect(width == 8192.f, "sky world width");
  };
  FieldRequest request{1234};
  glm::vec2 center(256.f);
  Expect(field.Update(request,center,128,0.f,compute), "first field");
  center.x += 512.f;
  Expect(!field.Update(request,center,256,.1f,compute), "async dispatch");
  Expect(ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
         "async sky started");
#ifdef _WIN32
  const auto check = [](bool live)
  {
    using namespace native_thread_stack_detail;
    if (!Enabled())
      return;
    const RegistryLock lock;
    const auto row = Rows[static_cast<size_t>(NativeThreadKind::SkyField)];
    Expect(row.active == unsigned(live) && row.peakActive == 1 &&
           row.entered == row.retired + row.active && !row.borrowed &&
           (row.reserved != 0) == live, "sky stack ownership");
  };
  check(true);
#endif
  int resolution = 256;
  if (transition == 1) field.Invalidate();
  if (transition == 2) ++request.seed;
  if (transition == 3) center.y -= 512.f;
  if (transition == 4) resolution = 128;
  if (transition == 5) { request.uniform = true; request.uniform_value = 73; }
  const bool replacement = transition == 1 || transition == 2 || transition == 5;
  Expect(field.Update(request,center,resolution,.2f,compute) == replacement,
         "only a first field, new world or uniform replaces immediately");
  Expect(field.Busy() && calls == (replacement ? 3 : 2), "single async slot");
  const auto snapshot = field.Data();
  release.set_value();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  int installs = 0;
  while (field.Busy() && std::chrono::steady_clock::now() < deadline)
  {
    installs += field.Update(request,center,resolution,.3f,compute);
    if (field.Busy()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  Expect(!field.Busy() && installs == (replacement ? 0 : 1), "only current result installed");
  Expect(field.Center() == center && field.Resolution() == resolution &&
         field.Data().size() == size_t(resolution)*resolution, "installed sky dimensions");
  if (replacement) Expect(snapshot == field.Data(), "no stale overwrite");
  Expect(!field.Update(request,center,resolution,.4f,compute) && !field.Busy() &&
         calls == (transition == 0 ? 2 : 3), "no duplicate after collection");
#ifdef _WIN32
  check(false);
#endif
}
} // namespace

int main()
{
  for (int transition = 0; transition <= 5; ++transition)
    CheckSkyWorker(transition);
  cutum::BiomeEnvironmentSample biome;
  biome.SurfaceHeight = 72;
  biome.Temperature = 0.5f;
  biome.Moisture = 0.6f;
  biome.PrecipitationMultiplier = 1.0f;
  biome.WindExposure = 1.0f;

  cutum::UWeatherFrontField field(0xC0B47AULL);
  const glm::vec3 sample_position(-1300.0f, 80.0f, 527.0f);
  const auto first =
      field.SampleAt(sample_position, biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  const auto repeat =
      field.SampleAt(sample_position, biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  Expect(first.CloudCoverage == repeat.CloudCoverage &&
             first.PrecipitationIntensity == repeat.PrecipitationIntensity,
         "sample is deterministic at fixed seed and field time");
  Expect(first.CloudCoverage >= 0.0f && first.CloudCoverage <= 1.0f &&
             first.PrecipitationIntensity >= 0.0f &&
             first.PrecipitationIntensity <= 1.0f &&
             first.SnowFraction >= 0.0f && first.SnowFraction <= 1.0f &&
             first.FogFactor >= 1.0f && first.FogFactor <= 1.8f &&
             first.SkyLightAttenuation >= 0.55f &&
             first.SkyLightAttenuation <= 1.0f &&
             first.SurfaceWetness >= 0.0f && first.SurfaceWetness <= 1.0f &&
             first.WindStrength >= 0.0f && first.WindStrength <= 1.0f,
         "weather outputs stay in normalized bounds");
  Expect(std::isfinite(first.WindDirection.x) &&
             std::isfinite(first.WindDirection.y),
         "wind direction stays finite");

  cutum::BiomeEnvironmentSample arid_biome = biome;
  arid_biome.PrecipitationMultiplier = 0.0f;
  const auto arid =
      field.SampleAt(sample_position, arid_biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  Expect(arid.PrecipitationIntensity == 0.0f,
         "arid biome profile suppresses precipitation");

  const auto nearby = field.SampleAt(sample_position + glm::vec3(1, 0, 0),
                                     biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  Expect(std::abs(first.CloudCoverage - nearby.CloudCoverage) < 0.08f &&
             std::abs(first.PrecipitationIntensity -
                      nearby.PrecipitationIntensity) < 0.08f,
         "front edges blend smoothly at block scale");

  field.Tick(600.0f);
  const auto moved =
      field.SampleAt(sample_position, biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  bool field_moved = false;
  cutum::UWeatherFrontField initial_field(0xC0B47AULL);
  for (int z = -2048; z <= 2048 && !field_moved; z += 128)
  {
    for (int x = -2048; x <= 2048; x += 128)
    {
      const glm::vec2 point(static_cast<float>(x), static_cast<float>(z));
      if (std::abs(initial_field.SampleCloudCoverageAt(point) -
                   field.SampleCloudCoverageAt(point)) > 1.0e-3f)
      {
        field_moved = true;
        break;
      }
    }
  }
  Expect(field_moved, "weather field moves with simulation time");

  cutum::UWeatherFrontField restored(0xC0B47AULL);
  restored.SetSimulationTimeSec(field.GetSimulationTimeSec());
  const auto replayed =
      restored.SampleAt(sample_position, biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  Expect(replayed.CloudCoverage == moved.CloudCoverage &&
             replayed.PrecipitationIntensity == moved.PrecipitationIntensity,
         "seed and saved field clock reproduce the same weather");

  biome.Temperature = 0.2f;
  const auto cold =
      restored.SampleAt(sample_position, biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  biome.Temperature = 0.8f;
  const auto warm =
      restored.SampleAt(sample_position, biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  Expect(cold.SnowFraction > warm.SnowFraction,
         "temperature smoothly controls rain and snow phase");
  biome.SurfaceHeight = 48;
  biome.Temperature = 0.3f;
  const auto transition =
      restored.SampleAt(sample_position, biome, 48.0f, 0.00135f, 0.3f, 0.35f);
  Expect(transition.SnowFraction > 0.45f && transition.SnowFraction < 0.55f,
         "temperature threshold blends rain and snow continuously");
  return 0;
}
