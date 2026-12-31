#pragma once

#include "Test/Native/ModernPendingMaterialCapture.h"
#include <fstream>

namespace cutum::modern_pending_source_admission_fixture
{
inline void Run(const std::filesystem::path &cases, const std::filesystem::path &reportPath)
{
  using Json = nlohmann::json;
  const auto require = [](bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
  };
  require(!std::filesystem::exists(reportPath), "source admission report must be fresh");
  std::ifstream input(cases);
  Json corpus; input >> corpus;
  require(corpus.at("schema") == "modern-pending-source-gate-cases.v1", "source admission corpus schema");
  const auto row = [&](const char *name) -> const Json & {
    for (const auto &entry : corpus.at("rows"))
      if (entry.at("name") == name) return entry;
    throw std::runtime_error("missing independently frozen source admission row");
  };
  const auto &positive = row("actual-r1-camera-000");
  require(positive.at("frozen_full_optical_eligible") == true, "source-positive control is independently eligible");
  const auto owned = reportPath.parent_path() / (reportPath.stem().string() + "-owners");
  require(std::filesystem::create_directory(owned), "source admission needs fresh owned directory");
  ItemSurfaceFieldObservation observation;
  observation.ItemInstance = 117625122491269154ull;
  observation.Cell = {-326, -60, 51};
  auto owner = NativeModernPendingMaterialCapture::Create(owned, observation.ItemInstance,
      observation.Cell, {{"require_source_gate", true}});
  SceneLightSample pending;
  pending.state = SceneLightState::Transient;
  pending.field_incarnation = 11952;
  uint64_t sequence = 0;
  Json report{{"schema", "modern-pending-source-admission-test.v1"}, {"rows", Json::array()}};
  const auto prepare = [&](const Json &entry) {
    auto &frame = observation.Frame;
    frame = {};
    frame.RenderedFrameSequence = ++sequence;
    const auto &body = entry.at("input").at("body");
    const auto vec = [](const Json &value) {
      return glm::vec3(value.at(0).get<float>(), value.at(1).get<float>(), value.at(2).get<float>());
    };
    frame.BodyInputsRecorded = true;
    frame.BodyPosition = vec(body.at("position")); frame.BodyVelocity = vec(body.at("velocity"));
    frame.PhysicalSize = vec(body.at("physical_size")); frame.BodyAge = body.at("age").get<float>();
    frame.GroundScale = body.at("ground_scale").get<float>();
    frame.OnSupport = body.at("on_support"); frame.Flying = body.at("flying"); frame.Carried = body.at("carried");
    const auto &environment = entry.at("input").at("environment");
    frame.DayFactor = environment.at("day_night_factor"); frame.MoonFactor = environment.at("moon_night_factor");
    frame.SkyAttenuation = environment.at("weather_sky_attenuation");
    frame.Precipitation = environment.at("precipitation_intensity"); frame.MinAmbient = environment.at("min_ambient");
    frame.ProfileAmbient = .65f;
    frame.FogEnabled = frame.FogHorizontal = true;
    frame.FogStart = 16; frame.FogEnd = 128; frame.FogDensity = 1;
    owner->PrepareFrame(observation, {{"eligible_inspection", true}, {"visit", {{"inspection_capture_id", 27}}},
                                   {"camera", entry.at("input").at("camera")}});
  };
  const auto expect = [&](const char *name, bool admitted) {
    const bool actual = observation.Phase(pending, observation.Cell) == ItemSurfaceFieldPhase::Pending;
    require(actual == admitted, name);
    require(!owner->HasPending() && !owner->HasCurrent() && owner->Serialize().at("peak_scratch_bytes") == 0,
            "source admission cannot capture/release a phase or allocate GPU transfer scratch");
    report["rows"].push_back({{"name", name}, {"admitted", actual}, {"source_gate", owner->Serialize().at("source_gate")}});
  };
  prepare(positive); expect("source-positive-before-payload", true);
  const auto beforeRepeat = owner->Serialize().at("source_gate").at("phase_evaluations");
  expect("same-frame-source-decision-reused", true);
  require(owner->Serialize().at("source_gate").at("phase_evaluations") == beforeRepeat,
          "one source evaluation per phase paint despite repeated ordinary checks");
  auto current = pending;
  current.state = SceneLightState::Computed; current.field_revision = 1; current.packed = 15;
  require(!observation.Phase(current, observation.Cell), "Computed cannot precede a real Pending optical capture");
  for (const auto *name : {"native-r1-pending-000", "native-r1-current-001"})
  {
    const auto &negative = row(name);
    require(negative.at("frozen_full_optical_eligible") == false, "R1 rejected pose stays independently ineligible");
    prepare(negative); expect(name, false);
  }
  prepare(positive); observation.Frame.MinAmbient = -.01f; expect("negative-min-ambient", false);
  prepare(positive); observation.Frame.DayFactor = std::numeric_limits<float>::quiet_NaN(); expect("nonfinite-environment", false);
  prepare(positive); observation.Frame.FogHorizontal = false; expect("different-fog-domain", false);
  prepare(positive); observation.Frame.FogDensity = 0; expect("nonzero-zero-distance-fog", false);
  prepare(positive); observation.Frame.ProfileAmbient = 0; expect("different-shader-ambient", false);
  prepare(positive); expect("next-source-positive-recovers", true);
  auto unobserved = NativeModernPendingMaterialCapture::Create(owned, observation.ItemInstance, observation.Cell);
  prepare(row("native-r1-pending-000"));
  unobserved->PrepareFrame(observation, {{"eligible_inspection", true}, {"visit", Json::object()},
      {"camera", row("native-r1-pending-000").at("input").at("camera")}});
  require(observation.Phase(pending, observation.Cell) == ItemSurfaceFieldPhase::Pending &&
              unobserved->Serialize().at("source_gate").at("phase_evaluations") == Json::array({0, 0}),
          "source gate is opt-in and preserves existing transfer/default observation contract");
  require(std::filesystem::is_empty(owned), "metadata admission writes no optical payload");
  report["status"] = "PASS";
  report["scope"] = "CPU-only borrowed phase admission, raw-profile rejection and fixed per-paint cache; no GL, world or optical acceptance";
  std::ofstream output(reportPath);
  output << report.dump(2) << '\n';
  require(bool(output), "source admission report written");
}
} // namespace cutum::modern_pending_source_admission_fixture
