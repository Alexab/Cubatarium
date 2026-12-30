#pragma once

#include "Creatures/Visual/CreatureRenderStats.h"
#include "Gpu/GlIncludes.h"
#include <cstddef>
#include <memory>
#include <string>

namespace cutum
{

class IUWorldRenderReadModel;
class UShaderProgram;
class UTextRenderer;
class UTextureCubeStorage;
class TerrainGpuBufferCensus;

struct PerformanceOverlayTimings
{
  double DrawSceneMks{0.0};
  double WeatherStreakMks{0.0};
  double WeatherParticleMks{0.0};
  double SkyGradientMks{0.0};
  size_t ActiveWeatherParticles{0};
  CreatureRenderStats CreatureStats{};
};

class ULegacyHudPass
{
public:
  bool InitPreviewBuffers(
      const std::shared_ptr<UTextureCubeStorage> &textureCubeStorage);
  void DestroyPreviewBuffers();
  void DestroyGpuResources();

  void InspectGpuBuffers(TerrainGpuBufferCensus &out) const;

  void SetOverlayMargins(int left, int right, int top);
  void SetOverlayUiScale(float scale) noexcept
  {
    OverlayUiScale = scale > 0.0f && scale < 8.0f ? scale : 1.0f;
  }
  float GetOverlayUiScale() const noexcept { return OverlayUiScale; }
  void ShowTransientMessage(const std::string &msg, double seconds);

  void RenderPerformanceText(
      const std::shared_ptr<UTextRenderer> &textRenderer,
      const IUWorldRenderReadModel &world, int width, int height,
      double viewDuration, const PerformanceOverlayTimings &timings) const;
  void RenderCrosshair(const std::shared_ptr<UShaderProgram> &uiShader,
                       int width, int height);
  void RenderSimpleText(const std::shared_ptr<UTextRenderer> &textRenderer,
                        const IUWorldRenderReadModel &world, int width,
                        int height) const;
  void RenderGameplayFeedback(
      const std::shared_ptr<UTextRenderer> &textRenderer,
      const std::shared_ptr<UShaderProgram> &uiShader,
      const IUWorldRenderReadModel *world, int width, int height,
      float diagnosticAnimationSeconds);
  void RenderHotbarLabels(const std::shared_ptr<UTextRenderer> &textRenderer,
                          const IUWorldRenderReadModel &world, int width,
                          int height) const;
  void RenderActiveObjectPreview(
      const std::shared_ptr<UShaderProgram> &defaultShader,
      const IUWorldRenderReadModel *world,
      const std::shared_ptr<UTextureCubeStorage> &textureCubeStorage,
      int width, int height);
  void RenderChargeBar(const std::shared_ptr<UShaderProgram> &uiShader,
                       const IUWorldRenderReadModel *world, int width,
                       int height);

private:
  GLuint crosshairVAO{0};
  GLuint crosshairVBO{0};
  GLuint chargeBarVAO{0};
  GLuint chargeBarVBO{0};
  GLuint previewVAO{0};
  GLuint previewVBO{0};
  GLuint previewEBO{0};
  GLuint previewTexture{0};

  int OverlayMarginLeft{10};
  int OverlayMarginRight{10};
  int OverlayMarginTop{30};
  int OverlayMarginBottom{20};
  float OverlayUiScale{1.0f};
  std::string TransientMessage;
  double TransientMessageUntil{0.0};
};

} // namespace cutum
