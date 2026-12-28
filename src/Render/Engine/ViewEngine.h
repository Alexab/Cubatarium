#ifndef VIEWENGINE_H
#define VIEWENGINE_H

#include "Render/Camera/Camera.h"
#include "World/View/IUWorldCameraView.h"
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>

namespace cutum
{

class UViewEngine : public IUViewCameraProvider
{
public:
  UViewEngine();

  void GenerateSimpleCamera();

  bool AddCamera(std::shared_ptr<UCamera> camera);
  size_t AddCameraReturnId(std::shared_ptr<UCamera> camera);
  bool DelCamera(size_t index);

  std::shared_ptr<UCamera> GetActiveCamera() const;
  std::shared_ptr<UCamera> GetCamera(size_t index) const;
  bool SetActiveCamera(size_t index) override;

  std::shared_ptr<IUWorldCameraView> GetActiveCameraView() const override;
  std::shared_ptr<IUWorldCameraView>
  GetCameraView(size_t index) const override;
  std::shared_ptr<UCamera> GetConcreteCamera(size_t index) const override;
  size_t CreateUserCameraAt(const glm::vec3 &spawnEye) override;

  void UpdateFrameTime();
  void ResetAllKeyStatus();

  uint64_t GetDurationUpdateMks() const override;

private:
  std::map<size_t, std::shared_ptr<UCamera>> Cameras;

  size_t ActiveViewIndex;

  uint64_t DurationUpdateMks;
};

} // namespace cutum

#endif // VIEWENGINE_H
