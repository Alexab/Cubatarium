#pragma once

#include "World/Lighting/AsyncRelightDriver.h"
#include "World/Lighting/LitApplyInstaller.h"

namespace cutum
{

class UTerrainRelightQueue;
class UWorld;

// Unified lighting coordination facade owning the async relight driver and
// lit-apply installer, and providing coordinated access to the world's
// terrain relight queue.
class UTerrainRelightCoordinator
{
public:
  ULitApplyInstaller &Installer() noexcept { return LitInstaller; }
  const ULitApplyInstaller &Installer() const noexcept { return LitInstaller; }

  UAsyncRelightDriver &Driver() noexcept { return AsyncDriver; }
  const UAsyncRelightDriver &Driver() const noexcept { return AsyncDriver; }

  UTerrainRelightQueue *Queue(UWorld &world) const noexcept;
  const UTerrainRelightQueue *Queue(const UWorld &world) const noexcept;

  void Reset(UWorld &world) noexcept;

private:
  ULitApplyInstaller LitInstaller;
  UAsyncRelightDriver AsyncDriver;
};

} // namespace cutum
