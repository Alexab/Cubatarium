#pragma once

#include <glm/glm.hpp>

namespace cutum
{

class IUWorldRenderReadModel;

float SampleSkyExposure01(const IUWorldRenderReadModel &world,
                          const glm::vec3 &eye);
bool CanReceiveOutdoorPrecipitation(const IUWorldRenderReadModel &world,
                                    const glm::vec3 &eye);

} // namespace cutum
