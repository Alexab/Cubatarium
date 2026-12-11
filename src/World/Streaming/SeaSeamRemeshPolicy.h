#pragma once

#include "World/Math/ChunkMeshFace.h"
#include "World/Math/GridMath.h"
#include "World/Math/ChunkRepairEnvelope.h"
// BUDGET_MS: 0.0
// R06 field: when first drawable coverage publishes, remesh sea/subsea seams.
// Drawable stays out of InputsStillValid stamp (ADR Strategy A).
// E0 (111235): no 3x3 seamed expand; underwater Y = publisher_cy +/- 1 only.
// SoT 090834: air-near-fluid must NOT use underwater subsea_band (flicker).

#include <algorithm>
#include <cmath>

namespace cutum
{

/// Eye context for sea-seam remesh width (SoT 090834 air-view flicker).
enum class SeaSeamEyeContext : int
{
  Inland = 0,
  /// Eye above sea but near fluid — surface band only (not subsea_band=4).
  AirNearFluid = 1,
  /// Eye below sea+2 — full underwater publisher_cy slice + subsea band.
  Underwater = 2,
};

inline SeaSeamEyeContext ClassifySeaSeamEyeContext(float eye_y, float sea_level,
                                                   bool near_fluid_surface)
{
  if (eye_y < sea_level + 2.0f)
  {
    return SeaSeamEyeContext::Underwater;
  }
  if (near_fluid_surface)
  {
    return SeaSeamEyeContext::AirNearFluid;
  }
  return SeaSeamEyeContext::Inland;
}

/// True only for eye below sea — widens band / publisher_cy Y range.
inline bool SeaSeamEyeUsesUnderwaterBand(SeaSeamEyeContext ctx)
{
  return ctx == SeaSeamEyeContext::Underwater;
}

/// Surface band |cy-sea|<=2; underwater widens to subsea_band.
/// AirNearFluid uses surface_band (not subsea) — SoT 090834.
inline bool ShouldRemeshSeaSeamOnFirstDrawable(int chunk_cy, int sea_cy,
                                               SeaSeamEyeContext ctx,
                                               int surface_band = 2,
                                               int subsea_band = 4)
{
  const int band =
      SeaSeamEyeUsesUnderwaterBand(ctx) ? subsea_band : surface_band;
  return ChunkRepairAxisDistance(chunk_cy, sea_cy) <= band;
}

/// Compat: true = Underwater (wide), false = Inland (surface). Prefer enum API.
inline bool ShouldRemeshSeaSeamOnFirstDrawable(int chunk_cy, int sea_cy,
                                               bool underwater_wide,
                                               int surface_band = 2,
                                               int subsea_band = 4)
{
  return ShouldRemeshSeaSeamOnFirstDrawable(chunk_cy, sea_cy,
                                            underwater_wide
                                                ? SeaSeamEyeContext::Underwater
                                                : SeaSeamEyeContext::Inland,
                                            surface_band, subsea_band);
}

/// Inland / air-near-fluid surface: sea_level - CHUNK .. sea+2*CHUNK.
inline int SeaSeamRemeshMinYSurface(int sea_level, int chunk_size,
                                    int min_height)
{
  return RepairBlockBandLower(sea_level, chunk_size, min_height);
}

inline int SeaSeamRemeshMaxYSurface(int sea_level, int chunk_size,
                                    int max_height)
{
  return static_cast<int>(std::min<int64_t>(
      max_height, int64_t(sea_level) + int64_t(std::max(0, chunk_size)) * 2));
}

/// Underwater only: peer same publisher_cy. AirNearFluid/Inland: surface range.
inline bool TrySeaSeamRemeshYRangeForPublisher(int sea_level, int chunk_size,
                                            int max_height, int publisher_cy,
                                            SeaSeamEyeContext ctx,
                                            int &out_min_y, int &out_max_y,
                                            int min_height)
{
  out_min_y = 1;
  out_max_y = 0;
  if (chunk_size <= 0 || min_height > max_height)
    return false;
  const bool underwater = SeaSeamEyeUsesUnderwaterBand(ctx);
  const int64_t first = underwater ? int64_t(publisher_cy) * chunk_size
                                  : int64_t(sea_level) - chunk_size;
  const int64_t last = underwater ? first + chunk_size - 1
                                 : int64_t(sea_level) + int64_t(chunk_size) * 2;
  const int64_t clipped_first = std::max<int64_t>(min_height, first);
  const int64_t clipped_last = std::min<int64_t>(max_height, last);
  // An empty mathematical intersection must not become a boundary slice.
  // Preserve ordinary inverted endpoints when they are representable.
  if (clipped_first <= std::numeric_limits<int>::max() &&
      clipped_last >= std::numeric_limits<int>::min())
  {
    out_min_y = static_cast<int>(clipped_first);
    out_max_y = static_cast<int>(clipped_last);
  }
  return true;
}

inline void SeaSeamRemeshYRangeForPublisher(int sea_level, int chunk_size,
                                            int max_height, int publisher_cy,
                                            SeaSeamEyeContext ctx,
                                            int &out_min_y, int &out_max_y,
                                            int min_height)
{
  TrySeaSeamRemeshYRangeForPublisher(sea_level, chunk_size, max_height,
                                    publisher_cy, ctx, out_min_y, out_max_y,
                                    min_height);
}

inline void SeaSeamRemeshYRangeForPublisher(int sea_level, int chunk_size,
                                            int max_height, int publisher_cy,
                                            bool underwater_wide,
                                            int &out_min_y, int &out_max_y,
                                            int min_height)
{
  SeaSeamRemeshYRangeForPublisher(
      sea_level, chunk_size, max_height, publisher_cy,
      underwater_wide ? SeaSeamEyeContext::Underwater
                      : SeaSeamEyeContext::Inland,
      out_min_y, out_max_y, min_height);
}

/// Chunks dirtied per peer column when include_horizontal_neighbors=false.
inline int SeaSeamRemeshChunksPerPeerColumn(int sea_level, int chunk_size,
                                            int max_height, int publisher_cy,
                                            SeaSeamEyeContext ctx,
                                            int min_height)
{
  int min_y = 0;
  int max_y = 0;
  if (!TrySeaSeamRemeshYRangeForPublisher(sea_level, chunk_size, max_height,
                                         publisher_cy, ctx, min_y, max_y,
                                         min_height))
    return -1; // Unsupported profile is not a qualified zero-work count.
  if (min_y > max_y)
    return 0;
  const int cy0 = FloorDiv(min_y, chunk_size);
  const int cy1 = FloorDiv(max_y, chunk_size);
  const int64_t count = int64_t(cy1) - cy0 + 1;
  return count <= std::numeric_limits<int>::max() ? static_cast<int>(count) : -1;
}

inline int SeaSeamRemeshChunksPerPeerColumn(int sea_level, int chunk_size,
                                            int max_height, int publisher_cy,
                                            bool underwater_wide,
                                            int min_height)
{
  return SeaSeamRemeshChunksPerPeerColumn(
      sea_level, chunk_size, max_height, publisher_cy,
      underwater_wide ? SeaSeamEyeContext::Underwater
                      : SeaSeamEyeContext::Inland,
      min_height);
}

/// Shell face index on peer looking back at publisher (ChunkMeshSnapshot
/// faces). peer = publisher + delta; axis*2+(sign>0). Returns -1 if not a
/// face-nb.
inline int SeaSeamPeerFaceTowardPublisher(int delta_x, int delta_z)
{
  // Return the face on the neighbor that points back toward the publisher.
  if (!((delta_x == -1 || delta_x == 1) && delta_z == 0) &&
      !((delta_z == -1 || delta_z == 1) && delta_x == 0))
    return -1;
  return ChunkMeshFaceIndexForDelta({-delta_x, 0, -delta_z});
}

/// R2: remesh peer only while sticky overlay still owes that seam face.
inline bool PeerNeedsSeaSeamRemesh(bool overlay_active, uint8_t missing_faces,
                                   int face_toward_publisher)
{
  if (!overlay_active || face_toward_publisher < 0 || face_toward_publisher > 5)
  {
    return false;
  }
  return (missing_faces & static_cast<uint8_t>(1u << face_toward_publisher)) !=
         0;
}

/// Policy helper only: production first-drawable remesh stays face-toward +
/// sea-band (R2). Broaden-to-any-active-overlay was tried (W1 185830) and
/// regressed blacks/flicker — do not wire into CEC without a non-Dirty path.
inline bool ShouldRemeshStickyOverlayPeer(bool peer_drawable,
                                          bool peer_has_active_overlay,
                                          bool peer_face_toward_active,
                                          bool peer_in_sea_band)
{
  if (!peer_drawable)
  {
    return false;
  }
  // Production gate equivalent: face-toward OR (legacy) sea-band without
  // sticky.
  if (peer_face_toward_active)
  {
    return true;
  }
  if (peer_has_active_overlay && peer_in_sea_band)
  {
    return true;
  }
  return false;
}

/// SoT 111310 neutralize (sysreset): sea-surface peer remesh is sticky-face
/// only. FullyDark/void peer heal removed — KEEP prevent-emit distant walls.
inline bool ShouldRemeshSeaSurfaceDarkPeer(SeaSeamEyeContext ctx,
                                           bool peer_drawable,
                                           bool peer_in_surface_band,
                                           bool peer_face_toward_overlay,
                                           bool /*peer_fully_dark_or_void*/)
{
  if (!peer_drawable || !peer_in_surface_band)
  {
    return false;
  }
  (void)ctx;
  return peer_face_toward_overlay;
}

/// Compat alias — SoT 111310 first name.
inline bool ShouldRemeshAirNearFluidDarkPeer(SeaSeamEyeContext ctx,
                                             bool peer_drawable,
                                             bool peer_in_surface_band,
                                             bool peer_face_toward_overlay,
                                             bool peer_fully_dark_or_void)
{
  return ShouldRemeshSeaSurfaceDarkPeer(
      ctx, peer_drawable, peer_in_surface_band, peer_face_toward_overlay,
      peer_fully_dark_or_void);
}

} // namespace cutum
