#include "Render/Engine/BiomeDebugOverlayPass.h"

#include "Render/Camera/Camera.h"
#include "Render/Engine/SelectionOutlinePass.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <optional>

namespace cutum
{
namespace
{

glm::vec4 BiomeDebugColor(BiomeId biome)
{
  const float hue = static_cast<float>(BiomeIndex(biome)) * 0.618033988f;
  return glm::vec4(0.45f + 0.45f * std::sin(hue),
                   0.45f + 0.45f * std::sin(hue + 2.094f),
                   0.45f + 0.45f * std::sin(hue + 4.188f), 0.55f);
}

} // namespace

void UBiomeDebugOverlayPass::Render(
    const IUWorldRenderReadModel &world,
    const std::shared_ptr<UShaderProgram> &outlineShader,
    USelectionOutlinePass &outlinePass)
{
  const ProceduralSettings settings = world.GetProceduralSettings();
  if (!settings.DebugWorldGenOverlay)
  {
    return;
  }
  auto camera = world.GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }
  const glm::vec3 camPos = camera->GetRenderPosition();
  const int centerX = static_cast<int>(std::floor(camPos.x));
  const int centerZ = static_cast<int>(std::floor(camPos.z));
  constexpr int kRadius = 12;
  constexpr int kStep = 2;
  const glm::mat4 mvp = camera->GetMvpMatrix();

  for (int dx = -kRadius; dx <= kRadius; dx += kStep)
  {
    for (int dz = -kRadius; dz <= kRadius; dz += kStep)
    {
      const int worldX = centerX + dx;
      const int worldZ = centerZ + dz;
      const std::optional<int> surfaceY =
          world.FindHighestSolidY(worldX, worldZ);
      if (!surfaceY)
      {
        continue;
      }
      float temperature = 0.0f;
      float moisture = 0.0f;
      ComputeBiomeClimate(worldX, worldZ, settings.Seed, temperature, moisture);
      const float localHeightNorm = std::clamp(
          static_cast<float>(*surfaceY - settings.SeaLevel) /
              static_cast<float>(
                  std::max(1, settings.MaxHeight - settings.SeaLevel)),
          0.0f, 1.0f);
      const BiomeId biome =
          ClassifyBiome(temperature, moisture, localHeightNorm);
      const glm::vec4 color = BiomeDebugColor(biome);
      glm::mat4 model(1.0f);
      model = glm::translate(
          model, glm::vec3(static_cast<float>(worldX) + 0.5f,
                           static_cast<float>(*surfaceY) + 0.08f,
                           static_cast<float>(worldZ) + 0.5f));
      model = glm::scale(model, glm::vec3(0.92f, 0.04f, 0.92f));
      outlinePass.DrawBoxWireframe(outlineShader, mvp * model, color);
    }
  }
}

} // namespace cutum
