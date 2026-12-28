#ifndef UNDERWATERFOGPASS_H
#define UNDERWATERFOGPASS_H

#include "Core/Settings/RenderSettings.h"
#include "Render/Engine/CaveFog.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Engine/ShaderManager.h"
#include "World/Math/BlockTypes.h"
#include <array>
#include <glm/glm.hpp>
#include <memory>

namespace cutum
{

class IUWorldRenderReadModel;
class UCamera;
struct WeatherSample;

class UUnderwaterFogPass
{
public:
  void Update(IUWorldRenderReadModel &world, const RenderSettings &render,
              UFluidSurfaceMap &surface_map, const glm::vec3 &base_sky_color,
              const glm::mat3 &inv_view_rot = glm::mat3(1.0f),
              const WeatherSample *weather = nullptr,
              bool physicalMedium = false);
  void ApplyUniforms(const std::shared_ptr<UShaderProgram> &shader,
                     const glm::vec3 &camera_pos,
                     const UFluidSurfaceMap &surface_map,
                     bool apply_underwater_fog = true,
                     const IUWorldRenderReadModel *mediumWorld = nullptr) const;
  void ResetSkyTint(const glm::vec3 &base_sky_color);
  void ResetAtmosphericColors(const glm::vec3 &sky_tint,
                              const glm::vec3 &fog_color);

  const glm::vec3 &GetSkyTint() const { return SmoothedSkyTint; }
  const glm::vec3 &GetFogColor() const { return SmoothedFogColor; }
  const glm::vec3 &GetTargetFogColor() const { return TargetFogColor; }
  /// Distance fog and background of a camera that the sky does not reach.
  const CaveFogState &GetCaveFog() const { return CaveFog; }
  float GetFogStart() const { return FogStart; }
  float GetFogEnd() const { return FogEnd; }
  float GetFogMinBlend() const { return FogMinBlend; }
  float GetFogDensity() const { return FogDensity; }
  float GetFogEnabled() const { return FogEnabled; }
  float GetFogHorizontal() const { return FogHorizontal; }
  float GetAirFogEnabled() const { return AirFogEnabled; }
  float GetUnderwaterFogEnabled() const { return UnderwaterFogEnabled; }
  float GetUnderwaterFogStart() const { return UnderwaterFogStart; }
  float GetUnderwaterFogEnd() const { return UnderwaterFogEnd; }
  float GetUnderwaterFogMinBlend() const { return UnderwaterFogMinBlend; }
  float GetUnderwaterFogSubmerged() const { return UnderwaterFogSubmerged; }
  float GetFogHorizonBlend() const { return FogHorizonBlend; }
  /// Sky horizon band elevation (lower = thicker fog band near horizon).
  float GetFogHorizonElevation() const { return FogHorizonElevation; }
  float GetUnderwaterSkyAmount() const { return UnderwaterSkyAmount; }
  float GetScreenWaterlineNdc() const { return ScreenWaterlineNdc; }
  const glm::vec3 &GetUnderwaterFogColor() const { return UnderwaterFogColor; }

  const glm::vec3 &GetOverlayTintColor() const { return OverlayTintColor; }
  float GetOverlayTintAlpha() const { return OverlayTintAlpha; }
  BlockId GetOverlayBlockId() const { return OverlayBlockId; }

private:
  void UpdateCaveFog(const IUWorldRenderReadModel &world, const glm::vec3 &eye);

  CaveFogState CaveFog;
  glm::ivec3 RoofScanCell{0};
  int RoofScanAge{30};
  float RoofEnclosure{0.0f};
  glm::vec3 SmoothedSkyTint{0.5f, 0.7f, 1.0f};
  glm::vec3 SmoothedFogColor{0.05f, 0.15f, 0.35f};
  glm::vec3 TargetFogColor{0.05f, 0.15f, 0.35f};
  float FogStart{0.0f};
  float FogEnd{1000.0f};
  float FogMinBlend{0.0f};
  float FogEnabled{0.0f};
  float FogHorizontal{0.0f};
  float FogDensity{1.0f};
  float FogHorizonBlend{0.0f};
  float FogHorizonElevation{0.35f};
  bool WasUnderwaterFog{false};
  bool CameraInFluid{false};
  float UnderwaterSkyAmount{0.0f};
  float ScreenWaterlineNdc{-2.0f};
  glm::vec3 UnderwaterFogColor{0.05f, 0.15f, 0.35f};
  float AirFogEnabled{0.0f};
  float UnderwaterFogEnabled{0.0f};
  float UnderwaterFogStart{0.0f};
  float UnderwaterFogEnd{9.0f};
  float UnderwaterFogMinBlend{0.5f};
  float UnderwaterFogSubmerged{0.0f};
  float CameraColumnSurfaceY{1e9f};
  float CameraColumnFluidIndex{0.0f};
  float CameraColumnBottomBlockY{1e9f};
  std::array<glm::vec3, UFluidSurfaceMap::kMaxFluidShaderSlots>
      UnderwaterFogColors{};
  glm::vec3 OverlayTintColor{0.0f};
  float OverlayTintAlpha{0.0f};
  BlockId OverlayBlockId{BLOCK_AIR};
};

} // namespace cutum

#endif // UNDERWATERFOGPASS_H
