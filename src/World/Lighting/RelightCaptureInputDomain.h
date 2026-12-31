#pragma once

#include "World/Chunks/Chunk.h"
#include "World/Math/WorldVerticalProfile.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace cutum
{
/// Numeric envelope of one immutable capture input, not a queue admission
/// certificate. Counts describe supplied vectors, including duplicates. No
/// installed terrain, captured output set or historical peak is consulted.
struct RelightCaptureInputDomain
{
  uint64_t positions{}, air{}, samples{}, explicit_sections{};
  uint64_t columns{}, targets{}, immediate_reads{}, all_reads{};
  bool known{false}, explicit_mode{false};

  std::optional<uint64_t> TargetsUpper() const noexcept
  { return known ? std::optional<uint64_t>(targets) : std::nullopt; }
  std::optional<uint64_t> ReadsUpper() const noexcept
  { return known ? std::optional<uint64_t>(all_reads) : std::nullopt; }

  static bool Add(uint64_t a, uint64_t b, uint64_t &out) noexcept
  {
    constexpr auto unknown = UINT64_MAX;
    if (a == unknown || b >= unknown - a) return false;
    out = a + b; return true;
  }
  static bool Multiply(uint64_t a, uint64_t b, uint64_t &out) noexcept
  {
    if (a == UINT64_MAX || b == UINT64_MAX ||
        (b && a > (UINT64_MAX - 1) / b)) return false;
    out = a * b; return true;
  }

  /// Arithmetic only. Production Read supplies actual vector sizes and
  /// validates the coordinate domain before this result can be cached.
  static RelightCaptureInputDomain FromCounts(
      uint64_t p, uint64_t a, uint64_t s, uint64_t e, bool explicit_input,
      bool center, bool sky, uint64_t band_slices,
      uint64_t profile_slices) noexcept
  {
    RelightCaptureInputDomain out;
    out.positions=p; out.air=a; out.samples=s; out.explicit_sections=e;
    out.explicit_mode=explicit_input;
    if (p==UINT64_MAX || a==UINT64_MAX || s==UINT64_MAX || e==UINT64_MAX ||
        !profile_slices || profile_slices==UINT64_MAX ||
        band_slices>profile_slices) return out;
    if (!band_slices) { out.known=true; return out; }
    uint64_t base{}, extras{}, halo{}, vertical{}, local{};
    if (explicit_input) out.columns=out.targets=e;
    else
    {
      if (!Multiply(p,center?1:9,base) || !Add(a,s,extras) ||
          !Add(base,extras,out.columns) ||
          !Multiply(base,band_slices,out.targets) ||
          !Add(out.targets,extras,out.targets)) return out;
    }
    if (!Multiply(out.columns,9,halo) ||
        !Multiply(halo,profile_slices,vertical) ||
        !Multiply(out.targets,27,local)) return out;
    out.immediate_reads=std::min(local,vertical);
    out.all_reads=sky?vertical:out.immediate_reads;
    out.known=true;
    return out;
  }

  template<class Spec>
  static RelightCaptureInputDomain Read(
      const WorldVerticalProfile &profile, const Spec &spec,
      const std::vector<glm::ivec3> *sections=nullptr) noexcept
  {
    RelightCaptureInputDomain unknown;
    unknown.positions=spec.block_positions.size();
    unknown.air=spec.known_air_output_sections.size();
    unknown.samples=spec.light_sample_output_sections.size();
    unknown.explicit_sections=sections?sections->size():0;
    unknown.explicit_mode=sections!=nullptr;
    if (!profile.IsValid()) return unknown;
    const int low=std::max(profile.MinY,spec.min_world_y);
    const int high=std::min(profile.MaxY,spec.max_world_y);
    const auto slices=uint64_t(int64_t(profile.MaxChunkY(CHUNK_SIZE))-
                              profile.MinChunkY(CHUNK_SIZE)+1);
    const uint64_t band=high<low?0:uint64_t(int64_t(FloorDiv(high,CHUNK_SIZE))-
                                               FloorDiv(low,CHUNK_SIZE)+1);
    if (band)
    {
      // Halo block origins and final cells must remain addressable. This
      // qualifies supported inputs without changing the existing capture.
      const auto addressable=[](int x,int z,int margin) noexcept {
        constexpr int lo=std::numeric_limits<int>::min()/CHUNK_SIZE;
        constexpr int hi=std::numeric_limits<int>::max()/CHUNK_SIZE;
        return int64_t(x)-margin>=lo && int64_t(x)+margin<=hi &&
               int64_t(z)-margin>=lo && int64_t(z)+margin<=hi;
      };
      if (sections)
      {
        for (auto c:*sections)
          if (c.y>=FloorDiv(low,CHUNK_SIZE) && c.y<=FloorDiv(high,CHUNK_SIZE) &&
              !addressable(c.x,c.z,1)) return unknown;
      }
      else
      {
        for (auto p:spec.block_positions)
          if (!addressable(FloorDiv(p.x,CHUNK_SIZE),FloorDiv(p.z,CHUNK_SIZE),
                           spec.column_center_only?1:2)) return unknown;
        for (auto c:spec.known_air_output_sections)
          if (profile.SliceBounds(c.y,CHUNK_SIZE) &&
              !addressable(c.x,c.z,1)) return unknown;
        for (auto c:spec.light_sample_output_sections)
          if (profile.SliceBounds(c.y,CHUNK_SIZE) &&
              !addressable(c.x,c.z,1)) return unknown;
      }
    }
    return FromCounts(unknown.positions,unknown.air,unknown.samples,
                      unknown.explicit_sections,unknown.explicit_mode,
                      spec.column_center_only,spec.include_skylight,band,slices);
  }
};
} // namespace cutum
