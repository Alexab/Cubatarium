#include "World/Fluids/FluidSurfaceColumnSlice.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Render/Diagnostics/WestWetProgress.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/Core/FluidSurfaceScanTuning.h"
#include "World/Math/GridMath.h"
#include "World/Fluids/FluidColumnSummary.h"
#include "World/Math/GridMath.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace cutum
{

uint64_t gFluidPackCacheHits = 0;
uint64_t gFluidPackWorldEpoch = 1;

namespace
{

uint64_t SteadyNowMs()
{
  using clock = std::chrono::steady_clock;
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          clock::now().time_since_epoch())
          .count());
}

/// Incomplete tops-only entries older than this are rejected (A21 P6).
constexpr uint64_t kIncompleteTileMaxAgeMs = 2000;

bool IsFluidSurfaceBlock(BlockId id, const UBlockRegistry &registry)
{
  return registry.IsLiquid(id) &&
         registry.GetRenderStyle(id) == BlockRenderStyle::Fluid;
}

struct FluidPackCacheEntry
{
  uint64_t hash{0};
  int height{0};
  int y_min{0};
  uint64_t content_rev{0};
  uint64_t catalog_rev{0};
  uint64_t fluid_id_hash{0};
  /// A21 P6: reject incomplete-tile reuse after world epoch bump / age.
  uint64_t world_epoch{0};
  uint64_t stored_steady_ms{0};
  bool incomplete{false};
  BlockId representative_fluid_id{BLOCK_AIR};
  std::vector<int16_t> tops;
  FluidSurfaceColumnSlice slice;
  bool has_slice{false};
  /// A39 P4: PreferGpu rebuild scheduled (keep FluidSurfaceDirty until
  /// Install).
  bool prefer_gpu_retry{false};
};

std::unordered_map<glm::ivec3, FluidPackCacheEntry, IVec3Hash> &
FluidPackReuseCache()
{
  static std::unordered_map<glm::ivec3, FluidPackCacheEntry, IVec3Hash> cache;
  return cache;
}

uint64_t HashFluidFlags(const std::vector<uint8_t> &flags)
{
  uint64_t h = 14695981039346656037ull;
  for (uint8_t b : flags)
  {
    h ^= static_cast<uint64_t>(b);
    h *= 1099511628211ull;
  }
  return h;
}

uint64_t CatalogRevOf(const UBlockRegistry &registry)
{
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  return catalog
             ? static_cast<uint64_t>(reinterpret_cast<uintptr_t>(catalog.get()))
             : 0ull;
}

uint64_t ContentRevOf(const UBlockWorld &world, glm::ivec3 groundChunkCoord,
                      int y_min, int y_max)
{
  // A31-02: stamp all Y slices in the scanned band (not only ground cy=0).
  uint64_t h = 14695981039346656037ull;
  const int cy0 = FloorDiv(y_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(y_max, CHUNK_SIZE);
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    uint64_t rev = 0;
    const glm::ivec3 c(groundChunkCoord.x, cy, groundChunkCoord.z);
    if (const UChunk *chunk = world.GetChunkManager().GetChunk(c))
    {
      rev = chunk->GetContentRevision();
    }
    h ^= rev + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
  }
  return h;
}

bool TryBuildSliceGpu(const UBlockWorld &world, UBlockRegistry &registry,
                      glm::ivec3 groundChunkCoord, int scanHintY,
                      FluidSurfaceColumnSlice &slice, bool *out_deferred,
                      bool allow_over_deadline)
{
  if (out_deferred)
  {
    *out_deferred = false;
  }
  if (!PreferGpuFluidColumnScan())
  {
    return false;
  }
  const int scan_up = FluidSurfaceScanTuning::ScanUp;
  const int scan_down = FluidSurfaceScanTuning::ScanDown;
  const int y_max = scanHintY + scan_up;
  const int y_min = scanHintY - scan_down;
  const int height = y_max - y_min + 1;
  if (height <= 0)
  {
    return false;
  }
  const int n = CHUNK_SIZE;
  const glm::ivec3 origin(groundChunkCoord.x * CHUNK_SIZE, 0,
                          groundChunkCoord.z * CHUNK_SIZE);
  const uint64_t content_rev =
      ContentRevOf(world, groundChunkCoord, y_min, y_max);
  const uint64_t catalog_rev = CatalogRevOf(registry);
  auto &cache = FluidPackReuseCache();
  // A22 S5: stamp hit before height×16×16 GetBlock (manual/AF fluid spikes).
  {
    const auto cit0 = cache.find(groundChunkCoord);
    if (cit0 != cache.end() && cit0->second.has_slice &&
        cit0->second.height == height && cit0->second.y_min == y_min &&
        cit0->second.content_rev == content_rev &&
        cit0->second.catalog_rev == catalog_rev &&
        cit0->second.world_epoch == gFluidPackWorldEpoch &&
        !cit0->second.incomplete)
    {
      slice = cit0->second.slice;
      ++gFluidPackCacheHits;
      return true;
    }
    if (cit0 != cache.end() && cit0->second.incomplete &&
        cit0->second.world_epoch == gFluidPackWorldEpoch &&
        cit0->second.height == height && cit0->second.y_min == y_min &&
        cit0->second.content_rev == content_rev &&
        cit0->second.catalog_rev == catalog_rev)
    {
      const uint64_t age = SteadyNowMs() - cit0->second.stored_steady_ms;
      if (age <= kIncompleteTileMaxAgeMs && cit0->second.has_slice)
      {
        slice = cit0->second.slice;
        ++gFluidPackCacheHits;
        return true;
      }
    }
  }
  const int cy0 = FloorDiv(y_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(y_max, CHUNK_SIZE);
  bool any_non_air_section = false;
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const UChunk *chunk = world.GetChunkManager().GetChunk(
        glm::ivec3(groundChunkCoord.x, cy, groundChunkCoord.z));
    if (chunk && !chunk->IsAirOnly())
    {
      any_non_air_section = true;
      break;
    }
  }
  if (!any_non_air_section)
  {
    cache.erase(groundChunkCoord);
    return true; // empty slice already initialized by caller
  }

  // A25 R5 / A37 H5: defer only under real main-thread budget pressure.
  // Static hitch estimate alone must not force PreferGpu off the cold build
  // path (flags+GPU); hitch reject lives on the sync fallthrough below.
  if (!allow_over_deadline)
  {
    const bool defer = ShouldDeferFluidFullColumnScan(
        height, /*has_usable_incomplete=*/false,
        UFrameDeadline::ShouldDeferProducer(/*critical_progress=*/false));
    if (defer)
    {
      // A36 S5: if last-good exists, return it without height×16×16 flags scan.
      const auto cit_lg = cache.find(groundChunkCoord);
      if (cit_lg != cache.end() && cit_lg->second.has_slice &&
          cit_lg->second.world_epoch == gFluidPackWorldEpoch)
      {
        slice = cit_lg->second.slice;
        ++gFluidPackCacheHits;
        if (out_deferred)
        {
          *out_deferred = true;
        }
        return false;
      }
      // A38 R5 / A39 P4: mark Pending + PreferGpu retry (keep dirty until
      // Install).
      {
        FluidPackCacheEntry &pending = cache[groundChunkCoord];
        pending.world_epoch = gFluidPackWorldEpoch;
        pending.content_rev = content_rev;
        pending.catalog_rev = catalog_rev;
        pending.y_min = y_min;
        pending.height = height;
        pending.incomplete = true;
        pending.has_slice = false;
        pending.prefer_gpu_retry = true;
        pending.stored_steady_ms = SteadyNowMs();
      }
      if (out_deferred)
      {
        *out_deferred = true;
      }
      return false;
    }
  }
  int ox = origin.x;
  int oz = origin.z;
  WrapFluidSurfaceOrigin(ox, oz, /*map_w=*/n * 1024, /*map_h=*/n * 1024);
  (void)ox;
  (void)oz;
  std::vector<uint8_t> flags(static_cast<size_t>(height * n * n), 0);
  uint64_t scan_fluid_id_hash = 14695981039346656037ull;
  BlockId scan_representative = BLOCK_AIR;
  bool any_fluid = false;
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const UChunk *chunk = world.GetChunkManager().GetChunk(
        glm::ivec3(groundChunkCoord.x, cy, groundChunkCoord.z));
    if (!chunk || chunk->IsAirOnly())
    {
      continue;
    }
    const auto &data = chunk->GetData();
    const int sec_y0 = std::max(y_min, cy * CHUNK_SIZE);
    const int sec_y1 = std::min(y_max, (cy + 1) * CHUNK_SIZE - 1);
    for (int wy = sec_y0; wy <= sec_y1; ++wy)
    {
      const int ly = wy - y_min;
      const int local_y = wy - cy * CHUNK_SIZE;
      const int y_stride = local_y * CHUNK_SIZE;
      uint8_t *flag_row = flags.data() + static_cast<size_t>(ly * n * n);
      for (int lz = 0; lz < n; ++lz)
      {
        const int z_base = y_stride + lz * (CHUNK_SIZE * CHUNK_SIZE);
        uint8_t *flag_z = flag_row + static_cast<size_t>(lz * n);
        for (int lx = 0; lx < n; ++lx)
        {
          const BlockId id = data[static_cast<size_t>(z_base + lx)];
          if (id != BLOCK_AIR && IsFluidSurfaceBlock(id, registry))
          {
            flag_z[lx] = 1;
            any_fluid = true;
            scan_fluid_id_hash ^= static_cast<uint64_t>(id);
            scan_fluid_id_hash *= 1099511628211ull;
            if (scan_representative == BLOCK_AIR)
            {
              scan_representative = id;
            }
          }
        }
      }
    }
  }
  if (!any_fluid)
  {
    cache.erase(groundChunkCoord);
    return true; // empty slice already initialized by caller
  }

  const uint64_t pack_hash = HashFluidFlags(flags);
  const auto cit = cache.find(groundChunkCoord);
  // Full-slice hit requires occupancy + fluid identity + world/catalog stamps.
  // Occupancy-only match must not reuse water→lava FluidId payloads.
  // Incomplete tiles: reject after world epoch bump or age timeout.
  auto incomplete_ok = [&](const FluidPackCacheEntry &e) -> bool
  {
    if (!e.incomplete)
    {
      return true;
    }
    if (e.world_epoch != gFluidPackWorldEpoch)
    {
      return false;
    }
    const uint64_t age = SteadyNowMs() - e.stored_steady_ms;
    return age <= kIncompleteTileMaxAgeMs;
  };
  if (cit != cache.end() && cit->second.hash == pack_hash &&
      cit->second.height == height && cit->second.y_min == y_min &&
      cit->second.content_rev == content_rev &&
      cit->second.catalog_rev == catalog_rev &&
      !FluidMaterialIdentityChanged(
          cit->second.fluid_id_hash, scan_fluid_id_hash,
          cit->second.representative_fluid_id, scan_representative) &&
      cit->second.has_slice && incomplete_ok(cit->second))
  {
    slice = cit->second.slice;
    ++gFluidPackCacheHits;
    return true;
  }

  std::vector<int16_t> tops;
  if (cit != cache.end() && cit->second.hash == pack_hash &&
      cit->second.height == height && cit->second.y_min == y_min &&
      incomplete_ok(cit->second))
  {
    // Identical occupancy pack — reuse tops, skip scan. FluidId cells
    // are still re-read from the world below (identity may differ).
    tops = cit->second.tops;
  }
  else
  {
    if (!TryGpuScanFluidColumns(flags.data(), height, tops))
    {
      return false;
    }
    FluidPackCacheEntry entry;
    entry.hash = pack_hash;
    entry.height = height;
    entry.y_min = y_min;
    entry.content_rev = content_rev;
    entry.catalog_rev = catalog_rev;
    entry.fluid_id_hash = scan_fluid_id_hash;
    entry.representative_fluid_id = scan_representative;
    entry.tops = tops;
    entry.world_epoch = gFluidPackWorldEpoch;
    entry.stored_steady_ms = SteadyNowMs();
    entry.incomplete = true; // tops only until full slice written below
    cache[groundChunkCoord] = std::move(entry);
  }

  for (int lz = 0; lz < n; ++lz)
  {
    for (int lx = 0; lx < n; ++lx)
    {
      const int16_t local_top = tops[static_cast<size_t>(lz * n + lx)];
      if (local_top < 0)
      {
        continue;
      }
      const int surface_y = y_min + local_top;
      const int bx = origin.x + lx;
      const int bz = origin.z + lz;
      const BlockId top_id = world.GetBlock(glm::ivec3(bx, surface_y, bz));
      int bottom_y = surface_y;
      // Walk packed flags instead of a second GetBlock column scan.
      for (int ly = local_top - 1; ly >= 0; --ly)
      {
        if (!flags[static_cast<size_t>((ly * n + lz) * n + lx)])
        {
          break;
        }
        bottom_y = y_min + ly;
      }
      slice.SurfaceBlockY[lz][lx] = static_cast<int16_t>(surface_y);
      slice.BottomBlockY[lz][lx] = static_cast<int16_t>(bottom_y);
      slice.FluidId[lz][lx] = top_id;
    }
  }
  FluidPackCacheEntry &stored = cache[groundChunkCoord];
  stored.hash = pack_hash;
  stored.height = height;
  stored.y_min = y_min;
  stored.content_rev = content_rev;
  stored.catalog_rev = catalog_rev;
  // Same identity domain as the hit check (scan-time fluid cells), not the
  // 2D surface map — occupancy-matched water→lava must still miss.
  stored.fluid_id_hash = scan_fluid_id_hash;
  stored.representative_fluid_id = scan_representative;
  stored.tops = tops;
  stored.slice = slice;
  stored.has_slice = true;
  stored.incomplete = false;
  stored.prefer_gpu_retry = false;
  stored.world_epoch = gFluidPackWorldEpoch;
  stored.stored_steady_ms = SteadyNowMs();
  return true;
}

} // namespace

uint8_t FluidSurfaceIndexForBlock(BlockId id, const UBlockRegistry &registry)
{
  if (id == BLOCK_AIR)
  {
    return 0;
  }
  const BlockId water_id = registry.GetIdByTypeName("water");
  if (water_id != BLOCK_AIR && id == water_id)
  {
    return 1;
  }
  const BlockId lava_id = registry.GetIdByTypeName("lava");
  if (lava_id != BLOCK_AIR && id == lava_id)
  {
    return 2;
  }
  if (registry.GetRenderStyle(id) == BlockRenderStyle::Fluid)
  {
    return 1;
  }
  return 0;
}

FluidSurfaceCpuBudget::FluidSurfaceCpuBudget(double allowanceMs)
    : Start_(std::chrono::steady_clock::now()),
      EstimateRemainingMs_(std::clamp(allowanceMs, 0.0, kSyncBudgetMs))
{
}

bool FluidSurfaceCpuBudget::TryStartColumn()
{
  // Charge the complete top scan and worst contiguous bottom walk up front.
  if ((MediumReadsStarted_ && !SharedEstimateFits(kMaxReadsPerColumn)) ||
      !TryDebit(kColumnEstimateMs))
    return false;
  ++ColumnsStarted_;
  return true;
}

bool FluidSurfaceCpuBudget::SharedEstimateFits(int reads) const
{
  const auto &deadline = UFrameDeadline::Get();
  const double used = double(ColumnsStarted_) * kMaxReadsPerColumn + MediumReadsStarted_;
  return deadline.BudgetMs() <= 0.0 ||
         (used + reads) * kEstimatePerReadMs <= deadline.BudgetMs();
}

bool FluidSurfaceCpuBudget::TryStartMediumReads(int reads)
{
  if (reads <= 0 || !SharedEstimateFits(reads) ||
      !TryDebit(double(reads) * kEstimatePerReadMs))
    return false;
  MediumReadsStarted_ += reads;
  return true;
}

bool FluidSurfaceCpuBudget::TryDebit(double cost)
{
  const double elapsed =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - Start_).count();
  using west_wet_progress::ScanProgress;
  const auto noteRefusal = [&](unsigned ScanProgress::*counter, double sharedRemaining)
  {
    if (auto *row = west_wet_progress::Active; row && row->CurrentStep)
    {
      auto &scan=*row->CurrentStep;
      ++(scan.*counter);
      scan.LastEstimateLeftMs = EstimateRemainingMs_;
      scan.LastLocalLeftMs = kSyncBudgetMs - elapsed;
      scan.LastSharedBudgetMs = UFrameDeadline::Get().BudgetMs();
      scan.LastSharedRemainingMs = sharedRemaining;
    }
  };
  if (EstimateRemainingMs_ < cost)
  {
    noteRefusal(&ScanProgress::EstimateRefusals, -1.0);
    return false;
  }
  if (kSyncBudgetMs - elapsed < cost)
  {
    noteRefusal(&ScanProgress::ClockRefusals, -1.0);
    return false;
  }
  const double sharedRemaining = UFrameDeadline::Get().RemainingMs();
  if (sharedRemaining < cost)
  {
    noteRefusal(&ScanProgress::SharedDeadlineRefusals, sharedRemaining);
    return false;
  }
  EstimateRemainingMs_ -= cost;
  return true;
}

bool FluidSurfaceCpuBuild::Section::operator==(const Section &other) const
{
  return Incarnation == other.Incarnation && BlockRevision == other.BlockRevision &&
         Resident == other.Resident;
}

bool FluidSurfaceCpuBuild::Source::operator==(const Source &other) const
{
  return World == other.World && Ground == other.Ground &&
         WorldEpoch == other.WorldEpoch &&
         CatalogRevision == other.CatalogRevision && ScanHintY == other.ScanHintY &&
         MinY == other.MinY && MaxY == other.MaxY && Sections == other.Sections;
}

FluidSurfaceCpuBuild::Source FluidSurfaceCpuBuild::CaptureSource(
    const UBlockWorld &world, const UBlockRegistry &registry,
    uint64_t worldEpoch, glm::ivec3 ground, int scanHintY)
{
  const auto &profile = world.GetVerticalProfile();
  Source source{&world, ground, worldEpoch,
                GeometryCatalogRevision(registry.GetDefinitionsCatalogSnapshot()),
                scanHintY, profile.MinY, profile.MaxY};
  const int first = FloorDiv(scanHintY - FluidSurfaceScanTuning::ScanDown, CHUNK_SIZE);
  const int last = FloorDiv(scanHintY + FluidSurfaceScanTuning::ScanUp, CHUNK_SIZE);
  // Missing sections all contribute AIR to the existing block-ID scan.
  for (int cy = first; cy <= last; ++cy)
  {
    if (const auto *chunk = world.GetChunkManager().GetChunk({ground.x, cy, ground.z}))
    {
      source.Sections[static_cast<size_t>(cy - first)] =
          {chunk->GetIncarnation(), chunk->GetBlockIdRevision(), true};
    }
  }
  return source;
}

std::optional<glm::ivec3> FluidSurfaceCpuBuild::Ground() const
{
  if (Active_)
  {
    return Source_.Ground;
  }
  return std::nullopt;
}

const FluidSurfaceColumnSlice *FluidSurfaceCpuBuild::Step(
    const UBlockWorld &world, const UBlockRegistry &registry, uint64_t worldEpoch,
    glm::ivec3 ground, int scanHintY, FluidSurfaceCpuBudget &budget, int maxColumns)
{
  west_wet_progress::CpuStep observation(
      west_wet_progress::Active, ground, NextColumn_, budget.ColumnsStarted());
  const auto source = CaptureSource(world, registry, worldEpoch, ground, scanHintY);
  const auto noteChange = [&](const Source &now, unsigned flag)
  {
    if (!observation.Progress)
      return;
    auto &row = *observation.Progress;
    ++row.Resets;
    row.ResetMask |= flag;
    if (Source_.World != now.World) row.ResetMask |= west_wet_progress::World;
    if (Source_.WorldEpoch != now.WorldEpoch) row.ResetMask |= west_wet_progress::Epoch;
    if (Source_.Ground != now.Ground) row.ResetMask |= west_wet_progress::Ground;
    if (Source_.CatalogRevision != now.CatalogRevision) row.ResetMask |= west_wet_progress::Catalog;
    if (Source_.ScanHintY != now.ScanHintY) row.ResetMask |= west_wet_progress::ScanBand;
    if (Source_.MinY != now.MinY || Source_.MaxY != now.MaxY) row.ResetMask |= west_wet_progress::VerticalProfile;
    if (Source_.Sections != now.Sections) row.ResetMask |= west_wet_progress::Sections;
  };
  if (!Active_ || !(Source_ == source))
  {
    if (observation.Progress && !Active_)
      ++observation.Progress->Starts;
    else if (observation.Progress)
      noteChange(source, 0);
    Source_ = source;
    Active_ = true;
    Slice_ = FluidSurfaceColumnSlice{};
    NextColumn_ = 0;
  }

  const int remaining = CHUNK_SIZE * CHUNK_SIZE - NextColumn_;
  const int end = NextColumn_ + std::clamp(maxColumns, 0, remaining);
  while (NextColumn_ < end && budget.TryStartColumn())
  {
    const int lx = NextColumn_ % CHUNK_SIZE;
    const int lz = NextColumn_ / CHUNK_SIZE;
    const auto column = FindFluidColumnSurfaceAt(
        world, registry, ground.x * CHUNK_SIZE + lx, ground.z * CHUNK_SIZE + lz,
        scanHintY);
    if (column.valid)
    {
      Slice_.SurfaceBlockY[lz][lx] = static_cast<int16_t>(column.surfaceBlockY);
      Slice_.BottomBlockY[lz][lx] = static_cast<int16_t>(column.bottomBlockY);
      Slice_.FluidId[lz][lx] = column.fluidId;
    }
    ++NextColumn_;
  }
  observation.RecordColumns(budget.ColumnsStarted());
  if (NextColumn_ != CHUNK_SIZE * CHUNK_SIZE)
  {
    return nullptr;
  }
  const auto finalSource = CaptureSource(world, registry, worldEpoch, ground, scanHintY);
  if (!(Source_ == finalSource))
  {
    noteChange(finalSource, west_wet_progress::FinalValidation);
    Reset();
    return nullptr;
  }
  if (observation.Progress)
    ++observation.Progress->CpuComplete;
  return &Slice_;
}

FluidSurfaceColumnSlice
BuildFluidSurfaceColumnSlice(const UBlockWorld &world, UBlockRegistry &registry,
                             glm::ivec3 groundChunkCoord, int scanHintY,
                             bool allow_over_deadline)
{
  FluidSurfaceColumnSlice slice;
  for (int lz = 0; lz < CHUNK_SIZE; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE; ++lx)
    {
      slice.SurfaceBlockY[lz][lx] = FluidSurfaceColumnSlice::kNoSurface;
      slice.BottomBlockY[lz][lx] = FluidSurfaceColumnSlice::kNoSurface;
      slice.FluidId[lz][lx] = BLOCK_AIR;
    }
  }

  bool deferred = false;
  if (TryBuildSliceGpu(world, registry, groundChunkCoord, scanHintY, slice,
                       &deferred, allow_over_deadline))
  {
    return slice;
  }
  // A31-02 / A37 H5: deferred pending/last-good must NOT fall through to sync.
  if (deferred)
  {
    return slice;
  }
  // A37 H5: under hitch pressure without GPU path — return empty, no sync
  // 16×16.
  {
    const int scan_up = FluidSurfaceScanTuning::ScanUp;
    const int scan_down = FluidSurfaceScanTuning::ScanDown;
    const int height = (scanHintY + scan_up) - (scanHintY - scan_down) + 1;
    const double est_ms =
        static_cast<double>(std::max(height, 1)) * 256.0 * 0.0004;
    if (UFrameDeadline::ShouldDeferProducer(/*critical_progress=*/false) ||
        ShouldRejectFluidMapHitch(est_ms, 8.0))
    {
      return slice;
    }
  }

  const glm::ivec3 origin(groundChunkCoord.x * CHUNK_SIZE, 0,
                          groundChunkCoord.z * CHUNK_SIZE);
  for (int lz = 0; lz < CHUNK_SIZE; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE; ++lx)
    {
      const int bx = origin.x + lx;
      const int bz = origin.z + lz;
      const FluidColumnSurface column =
          FindFluidColumnSurfaceAt(world, registry, bx, bz, scanHintY);
      if (!column.valid)
      {
        continue;
      }
      slice.SurfaceBlockY[lz][lx] = static_cast<int16_t>(column.surfaceBlockY);
      slice.BottomBlockY[lz][lx] = static_cast<int16_t>(column.bottomBlockY);
      slice.FluidId[lz][lx] = column.fluidId;
    }
  }
  return slice;
}

uint64_t FluidSurfacePackCacheHits() { return gFluidPackCacheHits; }

void ResetFluidSurfacePackCacheHits() { gFluidPackCacheHits = 0; }

void ResetFluidSurfacePackReuseCache()
{
  FluidPackReuseCache().clear();
  // A21 P6: world switch / session reset invalidates incomplete-tile reuse.
  ++gFluidPackWorldEpoch;
}

void InvalidateFluidSurfacePackReuseEntry(glm::ivec3 groundChunkCoord)
{
  if (groundChunkCoord.y != 0)
  {
    groundChunkCoord.y = 0;
  }
  FluidPackReuseCache().erase(groundChunkCoord);
}

bool IsFluidPackPendingPreferGpuRetry(glm::ivec3 groundChunkCoord)
{
  if (groundChunkCoord.y != 0)
  {
    groundChunkCoord.y = 0;
  }
  const auto &cache = FluidPackReuseCache();
  const auto it = cache.find(groundChunkCoord);
  return it != cache.end() && it->second.incomplete &&
         it->second.prefer_gpu_retry &&
         it->second.world_epoch == gFluidPackWorldEpoch;
}

int DrainFluidSummaryCompletionsIntoPackCache(int max_n)
{
  struct Ctx
  {
    std::unordered_map<glm::ivec3, FluidPackCacheEntry, IVec3Hash> *cache;
  };
  Ctx ctx{&FluidPackReuseCache()};
  return DrainFluidSummaryCompletions(
      [](const FluidColumnSummary &sum, void *p)
      {
        auto *c = static_cast<Ctx *>(p);
        glm::ivec3 key = sum.ground_chunk;
        key.y = 0;
        FluidPackCacheEntry &entry = (*c->cache)[key];
        // A32 S5: install via TryInstallFluidColumnSummary semantics already
        // gated by DrainFluidSummaryCompletions (Installed vs StaleDiscarded).
        entry.content_rev = sum.content_rev;
        entry.catalog_rev = sum.catalog_rev;
        entry.y_min = sum.y_min;
        entry.height = sum.height;
        entry.fluid_id_hash = sum.fluid_id_hash;
        entry.representative_fluid_id = sum.representative_fluid_id;
        entry.tops = sum.tops;
        entry.world_epoch = sum.world_epoch;
        entry.stored_steady_ms = SteadyNowMs();
        entry.incomplete = true;
        // Tops-only until a full slice rebuild; keep prior slice if present.
        if (!entry.has_slice)
        {
          entry.has_slice = false;
        }
      },
      &ctx, max_n);
}

} // namespace cutum
