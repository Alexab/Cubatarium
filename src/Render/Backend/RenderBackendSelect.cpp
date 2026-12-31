#include "Render/Backend/RenderBackendFactory.h"

namespace cutum
{

RenderBackendSelection
URenderBackendFactory::Select(const RenderBackendCaps &caps)
{
  return SelectRenderBackend(caps);
}

} // namespace cutum
