#pragma once

#include "World/Lighting/SceneLightSample.h"
#include <filesystem>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

namespace cutum
{
struct ItemSurfaceFieldPrimitive
{
  size_t Primitive{0}, Node{0}, Material{0}, Indices{0};
  unsigned Program{0}, Texture{0};
  glm::mat4 Model{1.f}, Mvp{1.f};
  glm::vec3 Camera{0.f}, LightDirection{0.f}, FogColor{0.f}, Emissive{0.f};
  glm::vec4 Color{0.f};
  float UniformGain{0.f}, Ambient{0.f}, Fog{0.f}, Metallic{0.f}, Roughness{0.f};
  int InspectionMode{-1}, AlbedoUnit{-1}, ActiveTextureUnit{-1};
  bool UniformsPresent{false};
};

/// One selected physical loose item's witness through the current Paint.
/// The capture owner clears this before the next frame.
struct ItemSurfaceFieldFrame
{
  int BodyId{0};
  unsigned Admissions{0}, MatchingRequests{0};
  glm::vec3 BodyPosition{0.f}, SamplePosition{0.f};
  glm::ivec3 SampleCell{0};
  uint64_t WorldEpoch{0}, StreamingFrameEpoch{0}, RenderedFrameSequence{0};
  SceneLightSample OwnSample;
  glm::vec2 PresentationPair{0.f};
  std::filesystem::path ModelPath;
  float CpuGain{0.f}, DayFactor{0.f}, MoonFactor{0.f}, SkyAttenuation{0.f};
  float Precipitation{0.f}, MinAmbient{0.f};
  glm::vec3 ProfileCamera{0.f}, ProfileLightDirection{0.f}, ProfileFogColor{0.f};
  float ProfileAmbient{0.f}, FogStart{0.f}, FogEnd{0.f}, FogDensity{0.f};
  bool Physical{false}, OwnSampleUsed{false}, FramebufferSrgb{false};
  bool OnSupport{false}, RoundedCellSolid{false};
  bool FogEnabled{false}, FogHorizontal{false};
  std::vector<ItemSurfaceFieldPrimitive> Draws;
};

enum class ItemSurfaceFieldPhase { Pending, Current };

struct ItemSurfaceFieldObservation
{
  struct CapturedIdentity
  {
    uint64_t RenderedFrameSequence{0}, WorldEpoch{0}, FieldIncarnation{0};
    int BodyId{0};
  };

  uint64_t ItemInstance{0};
  glm::ivec3 Cell{0};
  std::optional<CapturedIdentity> PendingQueued, CurrentQueued;
  ItemSurfaceFieldFrame Frame;

  std::optional<ItemSurfaceFieldPhase> Phase(const SceneLightSample &sample,
                                             glm::ivec3 cell) const
  {
    if (cell != Cell || sample.field_incarnation == 0)
      return std::nullopt;
    if (!PendingQueued && sample.state == SceneLightState::Transient && !sample.IsReady())
      return ItemSurfaceFieldPhase::Pending;
    if (!CurrentQueued && sample.state == SceneLightState::Computed &&
        sample.field_revision != 0 && sample.IsReady())
      return ItemSurfaceFieldPhase::Current;
    return std::nullopt;
  }
};
} // namespace cutum
