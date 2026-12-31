#pragma once
// BUDGET_MS: 0.0  // perf-root P4: measure via Tracy; kill-switch required for new heuristics

#include <cstdint>

namespace cutum
{

// For drawable meshes without an explicit preview, settlement can affect
// the preview decision only through a stale image or a dark face.
template<class Settlement, class Repair>
bool NeedsDynamicLightPreview(bool stale, bool dark, bool revisions_match,
                              Settlement settled, Repair repair)
{
  if (!stale && !dark) return false;
  const bool current = settled();
  if (current && stale) return true;
  if (!dark || (current && revisions_match)) return false;
  return repair(current);
}

inline bool DarkFaceNeedsPreview(bool settled, bool pending_column,
                                 bool demand_repair, bool relight, bool remesh,
                                 bool old_policy)
{
  const bool owner = relight || remesh;
  const bool pending = pending_column || demand_repair || (!settled && owner);
  // Keep the drawable predecessor visible while its replacement is pending.
  // An unowned dark slice also needs preview under the current policy.
  return pending ? (owner || demand_repair) : !old_policy;
}

/// FZ2.7-B1: O(1) mesh-vs-light stale (replaces ChunkHasStaleDarkFaces hot path).
inline bool IsMeshLightStale(uint64_t meshed_light_revision,
                             uint64_t light_field_revision)
{
  return meshed_light_revision < light_field_revision;
}

/// GPU-resident stale: revision mismatch OR explicit invalid flag.
/// A21-07 / P4: equal-rev dark face is observational census, not proof of
/// invalid light (legal caves are fully dark). Callers that need geom-stale
/// dark reject keep a separate path.
inline bool IsMeshLightStaleGpu(bool gpu_resident, bool gpu_has_dark_face,
                                uint64_t meshed_light_revision,
                                uint64_t light_field_revision,
                                bool light_explicitly_invalid = false)
{
  (void)gpu_has_dark_face;
  if (!gpu_resident)
  {
    return false;
  }
  if (light_explicitly_invalid)
  {
    return true;
  }
  return IsMeshLightStale(meshed_light_revision, light_field_revision);
}

} // namespace cutum
