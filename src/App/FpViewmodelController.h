#ifndef FP_VIEWMODEL_CONTROLLER_H
#define FP_VIEWMODEL_CONTROLLER_H

#include "Render/Engine/CreatureLightCache.h"
#include <cstdint>
#include <memory>
#include <string>

namespace cutum
{

class UWorld;
class UCreature;
class UGeometryEngine;
class UItemDefinitionStorage;
class UBlockDefinitionStorage;
class UTextureCubeStorage;
class UCreatureTextureStorage;
class UShaderManager;
class UFpViewmodelRenderer;
enum class FpSwingKind : uint8_t;

/// Controls first-person viewmodel renderer lifetime, lighting, animations,
/// swing audio, and world overlay drawing (extracted from UApplication).
class UFpViewmodelController
{
public:
  UFpViewmodelController();
  ~UFpViewmodelController();

  bool Initialize(std::shared_ptr<UItemDefinitionStorage> items,
                  std::shared_ptr<UBlockDefinitionStorage> blocks,
                  std::shared_ptr<UTextureCubeStorage> cubes,
                  std::shared_ptr<UCreatureTextureStorage> creatureTextures,
                  std::shared_ptr<UShaderManager> shaders);

  void Update(UWorld *world, double dt);
  void DrawPlayerFpViewmodel(UWorld &world, UGeometryEngine *geometry,
                             int width, int height);
  void RenderIfEnabled(UWorld &world, UGeometryEngine *geometry, int width,
                       int height, bool minimalOverlayForBench,
                       bool paletteOpen);

  void NotifySwing(UWorld *world, FpSwingKind kind);
  void NotifyUseVisual(const std::string &presetId, bool hold);
  void ClearHeldVisual();
  void EndUseVisual();

  UFpViewmodelRenderer *GetRenderer() const noexcept { return Renderer.get(); }
  float ComputeFpItemLight(UWorld &world, const UCreature &actor);

private:
  std::unique_ptr<UFpViewmodelRenderer> Renderer;
  UCreatureLightCache FpLight;
};

} // namespace cutum

#endif // FP_VIEWMODEL_CONTROLLER_H
