#ifndef CPU_LIGHTING_SEED_BACKEND_H
#define CPU_LIGHTING_SEED_BACKEND_H

#include "World/Lighting/IULightingSeedBackend.h"

namespace cutum
{

class UWorld;

class UCpuLightingSeedBackend : public IULightingSeedBackend
{
public:
  UCpuLightingSeedBackend(UWorld &world, int relight_min, int relight_max,
                          bool cheap_seed_only = false);
  LightingSeedResult TrySeedColumnAtCommit(glm::ivec3 ground,
                                           double budget_ms) override;

private:
  UWorld &World;
  int RelightMin{0};
  int RelightMax{0};
  bool CheapSeedOnly{false};
};

} // namespace cutum

#endif
