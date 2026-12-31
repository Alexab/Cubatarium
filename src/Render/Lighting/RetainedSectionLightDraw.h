#pragma once

#include "Render/Lighting/SectionRenderLightBindings.h"
#include <optional>

namespace cutum
{

inline std::optional<std::array<uint32_t, 4>> PrepareRetainedSectionLightDraw(
    SectionRenderLightBindings &owner,
    const std::shared_ptr<SectionRenderLightBinding> &binding,
    const std::optional<SectionRenderLightSnapshot> &current)
{
  if (!binding || !binding->IsLive())
    return std::nullopt;
  // A published predecessor still has its own certified field while its
  // successor is being lit. Only a compatible field can replace it.
  if (current && current->MatchesGeometry(binding->GeometryInputs()))
    (void)owner.Refresh(binding, binding->WorldEpoch(), *current);
  return owner.PrepareDraw(binding);
}

} // namespace cutum
