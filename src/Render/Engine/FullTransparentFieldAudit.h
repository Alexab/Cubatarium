#pragma once

#include "World/View/ViewRayMath.h"
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace cutum::full_transparent_field
{
struct Target
{
  const char *Role;
  glm::ivec3 Cell;
  unsigned Block;
  int Face;
};

inline constexpr std::array<Target, 4> Targets{{
    {"near", {17, -39, 51}, 376, 4},
    {"far", {13, -43, 51}, 376, 1},
    {"opaque", {13, -44, 51}, 560, 4},
    {"hidden", {12, -45, 51}, 376, 4},
}};

// This witness is allocated only in the named opt-in CPU fixture.
struct Paint
{
  static constexpr size_t kMaxDraws = 32;
  uint64_t WorldEpoch{}, FrameEpoch{}, ProbeId{};
  glm::ivec4 Viewport{0};
  glm::ivec2 Pixel{0};
  glm::vec3 Camera{0.f};
  glm::mat4 ViewProjection{1.f};
  CameraSpaceRay Ray;
  int PassIndex{-1};
  bool Physical{}, Overflow{}, Logged{}, FieldsCurrent{true}, UniformsPresent{true};
  const char *Refusal{};
  std::array<bool, Targets.size()> Seen{};
  nlohmann::json Draws = nlohmann::json::array();
};

struct Run
{
  uint64_t WorldEpoch{}, LastReadyEpoch{};
  unsigned ReadyFrames{};
};

inline thread_local Paint *Active{};

inline Run &CurrentRun()
{
  static thread_local Run run;
  return run;
}

class Scope
{
public:
  explicit Scope(Paint *paint) : Previous(Active) { Active = paint; }
  ~Scope() { Active = Previous; }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;

private:
  Paint *Previous;
};
} // namespace cutum::full_transparent_field
