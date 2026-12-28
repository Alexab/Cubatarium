#pragma once

#include "Core/Settings/RenderSettings.h"
#include "World/Atmosphere/WorldAtmosphereTypes.h"
#include <glm/glm.hpp>
#include "Render/Engine/SkyCoverageField.h"
#include <memory>
#include <vector>

namespace cutum
{

class IUWorldRenderReadModel;
class UShaderProgram;
class UUnderwaterFogPass;

class USkyGradientPass
{
public:
  ~USkyGradientPass();
  void Draw(const std::shared_ptr<UShaderProgram> &sky_shader,
            const glm::vec4 &sky_color, const IUWorldRenderReadModel &world,
            const UUnderwaterFogPass &fog_pass,
            const WorldEnvironmentState &env, const RenderSettings &render,
            PerformancePreset preset, float elapsed_sec,
            const glm::mat3 &inv_view_rot, const glm::vec3 &camera_pos,
            const glm::mat4 &inv_projection, float horizon_boost = 0.0f);
  void InvalidateGpuResources();
  void InspectRenderImages(class RenderImageCensus &out) const;
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out) const;
  double GetLastDrawMs() const { return LastDrawMs; }

private:
  friend struct EffectsGpuStorageProbe;
  bool EnsureBuffers();
  void DestroyBuffers();
  bool UpdateWeatherFieldTexture(const IUWorldRenderReadModel &world,
                                 PerformancePreset preset, float elapsed_sec,
                                 const glm::vec3 &camera_pos);
  unsigned int SkyVao{0};
  unsigned int SkyVbo{0};
  unsigned int WeatherFieldTexture{0};
  SkyCoverageField Coverage;
  double LastDrawMs{0.0};
};

} // namespace cutum
