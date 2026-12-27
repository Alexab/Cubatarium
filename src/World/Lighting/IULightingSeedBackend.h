#ifndef IU_LIGHTING_SEED_BACKEND_H
#define IU_LIGHTING_SEED_BACKEND_H

#include <glm/glm.hpp>

namespace cutum
{

struct LightingSeedResult
{
  bool Applied{false};
  double ElapsedMs{0.0};
};

/// Backend capability: commit-time skylight seed (V3/E4 parity).
class IULightingSeedBackend
{
public:
  virtual ~IULightingSeedBackend() = default;
  virtual LightingSeedResult TrySeedColumnAtCommit(glm::ivec3 ground,
                                                   double budget_ms) = 0;
};

} // namespace cutum

#endif
