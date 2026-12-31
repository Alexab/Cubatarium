#pragma once

namespace cutum
{
// Only a fresh positive radius query can renew the eight-refresh hold.
// A skipped query carries no new evidence, even if the last output was true.
inline bool AdvanceMissProbeHold(bool probed, bool missing, int &remaining)
{
  if (probed && missing)
    remaining = 8;
  else if (remaining > 0)
    --remaining;
  return remaining > 0;
}
} // namespace cutum
