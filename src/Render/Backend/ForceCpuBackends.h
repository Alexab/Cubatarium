#pragma once
#include <cstdlib>

namespace cutum
{
inline bool ForceCpuBackendsRequested() noexcept
{
  const char *value = std::getenv("CUBATARIUM_FORCE_CPU");
  return value && value[0] == '1' && value[1] == '\0';
}
} // namespace cutum
