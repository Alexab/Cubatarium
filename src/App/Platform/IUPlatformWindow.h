#ifndef IU_PLATFORM_WINDOW_H
#define IU_PLATFORM_WINDOW_H

#include <glm/glm.hpp>
#include <memory>

namespace cutum
{

class UCore;
class UWorld;
class UGeometryEngine;
class UViewEngine;
class UTextRenderer;
class UApplication;
class TerrainGpuBufferCensus;

class IUPlatformWindow
{
public:
  virtual ~IUPlatformWindow() = default;

  virtual bool Initialize(int width, int height, const char *title) = 0;
  virtual void Run() = 0;
  virtual void Shutdown() = 0;
  virtual void PollEvents() = 0;
  virtual void SwapBuffers() = 0;
  virtual glm::ivec2 GetFramebufferSize() const = 0;
  virtual void
  InspectFlightCaptureGpuBuffers(TerrainGpuBufferCensus &) const
  {
  }
  virtual bool ShouldClose() const = 0;

  virtual void SetInstances(std::shared_ptr<UCore> core,
                            std::shared_ptr<UWorld> world,
                            std::shared_ptr<UGeometryEngine> geometries,
                            std::shared_ptr<UViewEngine> views) = 0;
  virtual void SetApplication(std::shared_ptr<UApplication> application) = 0;
  virtual void
  SetTextRenderer(std::shared_ptr<UTextRenderer> text_renderer) = 0;
};

} // namespace cutum

#endif
