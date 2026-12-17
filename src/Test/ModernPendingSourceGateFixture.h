#pragma once

#include "Test/Native/ModernPendingSourceGate.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace cutum::modern_pending_source_gate_fixture
{
using Json = nlohmann::json;
namespace gate = modern_pending_source_gate;

inline void Require(bool condition, const char *message)
{ if (!condition) throw std::runtime_error(message); }

inline gate::Input ReadInput(const Json &raw)
{
  // Deliberately consume only raw input fields. Recorded Model/MVP/View,
  // uniforms, geometry/texture bytes and optical payloads have no API here.
  gate::Input in;
  const auto &body = raw.at("body"), &camera = raw.at("camera"), &environment = raw.at("environment");
  in.BodyPosition = body.at("position").get<gate::Vec3>();
  in.BodyVelocity = body.at("velocity").get<gate::Vec3>();
  in.PhysicalSize = body.at("physical_size").get<gate::Vec3>();
  in.Age = body.at("age").get<double>(); in.GroundScale = body.at("ground_scale").get<double>();
  in.OnSupport = body.at("on_support").get<bool>(); in.Flying = body.at("flying").get<bool>();
  in.Carried = body.at("carried").get<bool>();
  in.CameraPosition = camera.at("position").get<gate::Vec3>();
  in.CameraFront = camera.at("front").get<gate::Vec3>();
  in.WorldUp = camera.at("world_up").get<gate::Vec3>();
  in.FovDegrees = camera.at("fov_deg").get<double>(); in.NearPlane = camera.at("near_plane").get<double>();
  in.FarPlane = camera.at("far_plane").get<double>(); in.AspectRatio = camera.at("aspect_ratio").get<double>();
  in.Viewport = camera.at("viewport").get<std::array<int, 4>>();
  in.DayFactor = environment.at("day_night_factor").get<double>();
  in.MoonFactor = environment.at("moon_night_factor").get<double>();
  in.SkyAttenuation = environment.at("weather_sky_attenuation").get<double>();
  in.Precipitation = environment.at("precipitation_intensity").get<double>();
  in.MinAmbient = environment.at("min_ambient").get<double>();
  return in;
}

inline Json Counts(const gate::Result &result)
{
  return {{"potential_item_pixels", result.PotentialItemPixels},
          {"unique_interior_depth", result.UniqueInteriorDepth},
          {"floor_separated", result.FloorSeparated}, {"eligible_geometry", result.EligibleGeometry}};
}
inline Json Candidate(const gate::Result &result)
{
  if (!result.FirstGeometryCandidate) return nullptr;
  const auto &point = *result.FirstGeometryCandidate;
  return {{"pixel", point.Pixel}, {"primitive", point.Primitive}, {"triangle", point.Triangle},
          {"expected_depth", point.Depth}, {"depth_interval", {point.Near, point.Far}},
          {"depth_arithmetic_budget", point.DepthArithmeticBudget},
          {"floor_depth_interval", {point.FloorNear, point.FloorFar}}};
}

inline void CheckSourceGeometry(const Json &corpus)
{
  const auto &pins = corpus.at("source_input_sha256").at("authored_geometry_atlas");
  Require(pins.at("model.gltf") == gate::SourceModelSha256 && pins.at("model.bin") == gate::SourceBinSha256 &&
              pins.at("textures/diffuse.png") == gate::SourceTextureSha256,
          "CPU corpus is not the pinned original modern item source");
  const auto &geometry = corpus.at("source_geometry");
  Require(geometry.at("center").get<gate::Vec3>() == gate::detail::SourceCenter,
          "compiled ground-support center differs from source corpus");
  const auto &parts = geometry.at("positions"), &indices = geometry.at("indices");
  Require(parts.is_array() && parts.size() == 3 && indices.is_array() && indices.size() == 3,
          "source corpus must contain all three original primitives");
  size_t vertex = 0, index = 0;
  for (size_t part = 0; part < 3; ++part)
  {
    const size_t base = vertex;
    for (const auto &position : parts[part])
    {
      Require(vertex < gate::detail::SourcePositions.size() &&
                  position.get<gate::Vec3>() == gate::detail::SourcePositions[vertex],
              "compiled source POSITION differs from independently decoded corpus");
      ++vertex;
    }
    for (const auto &value : indices[part])
    {
      Require(index < gate::detail::SourceIndices.size() &&
                  value.get<unsigned>() + base == gate::detail::SourceIndices[index],
              "compiled source triangle order differs from independently decoded corpus");
      ++index;
    }
  }
  Require(vertex == 120 && index == 204, "source corpus omits authored geometry");
}

inline void NegativeControls(const gate::Input &seed, Json &controls)
{
  using gate::EvaluateGeometry;
  const auto positive = EvaluateGeometry(seed);
  Require(positive.ValidInputs && positive.EligibleGeometry && positive.RawColorDomainSupported,
          "CPU guard controls need an independently eligible corpus seed");
  const auto reject = [&](const char *name, const gate::Input &input) {
    const auto observed = EvaluateGeometry(input);
    const bool passed = !observed.ValidInputs && !observed.EligibleGeometry && !observed.FirstGeometryCandidate;
    controls.push_back({{"name", name}, {"passed", passed}, {"refusal", int(observed.Reason)}});
    Require(passed, "source gate failed a raw profile/basis negative control");
  };
  auto input = seed; input.GroundScale = .5; reject("changed-source-body-scale", input);
  input = seed; input.PhysicalSize[0] *= 2; reject("changed-physical-size", input);
  input = seed; input.BodyPosition[0] += 1; reject("different-saved-body-location", input);
  input = seed; input.OnSupport = false; reject("not-on-support", input);
  input = seed; input.Flying = true; reject("flying-presentation", input);
  input = seed; input.Carried = true; reject("carried-presentation", input);
  input = seed; input.Age = -1; reject("negative-age", input);
  input = seed; input.Age = std::numeric_limits<double>::quiet_NaN(); reject("nonfinite-age", input);
  input = seed; input.Viewport[2] = 1600; reject("changed-viewport", input);
  input = seed; input.FovDegrees = 45; reject("changed-camera-lens", input);
  input = seed; input.WorldUp = {0, 0, 1}; reject("changed-world-up", input);
  input = seed; input.CameraFront = {0, 0, 0}; reject("degenerate-camera-basis", input);
  input = seed; input.CameraFront[1] = -input.CameraFront[1]; reject("not-downward-inspection", input);
  input = seed; input.MinAmbient = -1;
  auto result = EvaluateGeometry(input);
  bool passed = result.ValidInputs && result.EligibleGeometry && !result.RawColorDomainSupported &&
                Counts(result) == Counts(positive);
  controls.push_back({{"name", "negative-ambient-excluded-from-color-proof-not-geometry"}, {"passed", passed}});
  Require(passed, "geometry must not fabricate the independent source color-domain proof");
  input = seed; input.SkyAttenuation = std::numeric_limits<double>::infinity();
  result = EvaluateGeometry(input);
  passed = result.ValidInputs && result.EligibleGeometry && !result.RawColorDomainSupported &&
           Counts(result) == Counts(positive);
  controls.push_back({{"name", "nonfinite-environment-excluded-from-color-proof"}, {"passed", passed}});
  Require(passed, "nonfinite environment cannot qualify the source color envelope");
}

inline bool WriteExclusive(const std::filesystem::path &path, const Json &report)
{
  FILE *file = nullptr;
#ifdef _WIN32
  if (_wfopen_s(&file, path.c_str(), L"wbx") != 0) return false;
#else
  file = std::fopen(path.c_str(), "wbx");
#endif
  if (!file) return false;
  const auto text = report.dump(2) + "\n";
  const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
  return std::fclose(file) == 0 && written;
}

/// CPU-only entry used before any GLFW initialization. Evaluation itself uses
/// fixed stack arrays only; the separate test parser owns this finite corpus.
inline bool Run(const std::filesystem::path &casesFile, const std::filesystem::path &reportFile)
{
  Json report{{"schema", "modern-pending-source-gate-cpu.v1"}, {"status", "FAIL"},
    {"cases_file", std::filesystem::absolute(casesFile).generic_string()},
    {"rows", Json::array()}, {"controls", Json::array()}, {"no_gl_or_world", true},
    {"source_model_sha256", gate::SourceModelSha256}, {"source_bin_sha256", gate::SourceBinSha256},
    {"source_texture_sha256", gate::SourceTextureSha256},
    {"geometry_evaluator", "fixed 120 source positions/204 indices/68 triangles; raw binary32 camera+model input path; double projection; unchanged guard/floor arithmetic"},
    {"color_eligibility", "Separate frozen authored UV/mip/red lower-bound proof plus supported raw profile required; not measured by this geometry evaluator"},
    {"source_pixel", "First geometric point is diagnostic. Offline optical selector retains strongest RGB-width ordering."}};
  try
  {
    Require(!std::filesystem::exists(reportFile), "source gate output must be fresh");
    std::ifstream stream(casesFile, std::ios::binary);
    Require(stream.good(), "cannot open frozen source-gate corpus");
    Json corpus; stream >> corpus; stream.close();
    Require(corpus.at("schema") == "modern-pending-source-gate-cases.v1" &&
                corpus.at("status") == "SOURCE_ONLY_ORACLE_EXPECTATIONS_FROZEN" &&
                corpus.at("measured_rgba_depth_or_mip_payloads_read") == false,
            "CPU corpus is not a frozen metadata-only expectation");
    CheckSourceGeometry(corpus);
    const auto &rows = corpus.at("rows");
    Require(rows.is_array() && rows.size() == 1026, "CPU corpus must retain both 512-age sweeps and two R1 rejected poses");
    report["source_input_sha256"] = corpus.at("source_input_sha256");
    report["source_color_proof"] = corpus.at("proof");
    size_t eligible = 0, mismatches = 0, r1Rejected = 0;
    std::optional<gate::Input> seed;
    for (const auto &row : rows)
    {
      const auto input = ReadInput(row.at("input"));
      const auto observed = gate::EvaluateGeometry(input);
      const auto actual = Counts(observed);
      const bool full = row.at("frozen_full_optical_eligible").get<bool>();
      const auto &passingPixels = row.at("frozen_passing_pixels");
      bool candidateMember = !observed.FirstGeometryCandidate && passingPixels.empty();
      if (observed.FirstGeometryCandidate)
        for (const auto &pixel : passingPixels)
          candidateMember |= pixel.get<std::array<int, 2>>() == observed.FirstGeometryCandidate->Pixel;
      const bool matches = observed.ValidInputs && actual == row.at("expected") &&
                           observed.RawColorDomainSupported && observed.EligibleGeometry == full &&
                           passingPixels.size() == observed.FloorSeparated && candidateMember;
      Json observedRow{{"name", row.at("name")}, {"passed", matches}, {"expected", row.at("expected")},
                       {"actual", actual}, {"valid_inputs", observed.ValidInputs},
                       {"raw_color_domain_supported", observed.RawColorDomainSupported},
                       {"diagnostic_pixel_in_original_passing_set", candidateMember},
                       {"refusal", int(observed.Reason)}, {"diagnostic_candidate", Candidate(observed)},
                       {"frozen_full_optical_eligible", full}};
      report["rows"].push_back(std::move(observedRow));
      eligible += observed.EligibleGeometry; mismatches += !matches;
      if (!seed && observed.EligibleGeometry) seed = input;
      const auto name = row.at("name").get<std::string>();
      if (name.rfind("native-r1-", 0) == 0 && !observed.EligibleGeometry) ++r1Rejected;
    }
    report["case_count"] = rows.size(); report["eligible_count"] = eligible;
    report["mismatches"] = mismatches; report["native_r1_rejected_count"] = r1Rejected;
    Require(seed.has_value(), "no independently eligible source-gate control seed");
    NegativeControls(*seed, report["controls"]);
    Require(mismatches == 0 && r1Rejected == 2, "native source gate differs from frozen independent Python eligibility/counts");
    report["status"] = "PASS";
  }
  catch (const std::exception &error) { report["failure"] = error.what(); }
  const bool written = WriteExclusive(reportFile, report);
  return written && report.at("status") == "PASS";
}
} // namespace cutum::modern_pending_source_gate_fixture
