#pragma once
#include "World/Persistence/DeferredColumnAdmissionSource.h"

namespace cutum
{
// Same borrowed world context;numeric state/revision belong to the marker
// owner,independent of the deferred table. Four bits share one column node.
struct MarkerColumnAdmissionSource
{
  DeferredColumnAdmissionSource context;
  const void *owner{};
  size_t marker_kinds{};
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return owner&&marker_kinds==4?context.ColumnsUpper():std::nullopt;}
  std::optional<uint64_t> MarkerEntriesUpper() const noexcept
  {
    const auto columns=ColumnsUpper();
    if(!columns||*columns>(UINT64_MAX-1)/4)return std::nullopt;
    return *columns*4;
  }
  bool Same(const MarkerColumnAdmissionSource &s) const noexcept
  {return owner==s.owner&&marker_kinds==s.marker_kinds&&context.Same(s.context);}
};
}
