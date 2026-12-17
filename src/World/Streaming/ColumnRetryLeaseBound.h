#pragma once

#include "World/Streaming/ColumnRetrySampleSource.h"
#include <optional>

namespace cutum
{
// Same-call bound on protected target references of one actual request.
// AIR and sample vectors may refer to the same section. Count both references.
struct ColumnRetryLeaseBound
{
  ColumnRetrySampleSource guard;
  uint64_t air{}, samples{}, targets{};
  // Select AIR entries first, then sample entries. No selection is needed
  // for an aggregate or for an explicit request without sample outputs.
  std::optional<uint64_t> index;
  glm::ivec3 coord{};
  uint64_t lease{}, through{};
  bool active{}, bound{};

  std::optional<uint64_t> ReferencesUpper() const noexcept
  {
    if (!bound || !guard.Known() || !guard.member ||
        air != guard.air_outputs || samples != guard.sample_outputs ||
        guard.protected_outputs[0] > air || guard.protected_outputs[1] > samples ||
        bool(guard.owners & 16u) != bool(guard.protected_outputs[0]) ||
        bool(guard.owners & 32u) != bool(guard.protected_outputs[1]) ||
        air >= UINT64_MAX - samples || targets == UINT64_MAX)
      return std::nullopt;
    if (index && (*index >= air + samples ||
                  active != (lease && guard.frame <= through) ||
                  (active && !guard.protected_outputs[*index < air ? 0 : 1])))
      return std::nullopt;
    return air + samples;
  }

  bool Same(const ColumnRetryLeaseBound &other) const noexcept
  {
    return guard.Same(other.guard) && air == other.air && samples == other.samples &&
           targets == other.targets && index == other.index && coord == other.coord &&
           lease == other.lease && through == other.through && active == other.active &&
           bound == other.bound;
  }
};
}
