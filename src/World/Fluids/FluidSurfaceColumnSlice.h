#ifndef FLUIDSURFACECOLUMNSLICE_H
#define FLUIDSURFACECOLUMNSLICE_H

#include "World/Chunks/Chunk.h"
#include "World/Math/BlockTypes.h"
#include "World/Core/FluidSurfaceScanTuning.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace cutum
{

class UBlockRegistry;
class UBlockWorld;

struct FluidSurfaceColumnSlice
{
  static constexpr int16_t kNoSurface = INT16_MIN;
  int16_t SurfaceBlockY[CHUNK_SIZE][CHUNK_SIZE];
  int16_t BottomBlockY[CHUNK_SIZE][CHUNK_SIZE];
  BlockId FluidId[CHUNK_SIZE][CHUNK_SIZE];

  FluidSurfaceColumnSlice()
  {
    for (int lz = 0; lz < CHUNK_SIZE; ++lz)
    {
      for (int lx = 0; lx < CHUNK_SIZE; ++lx)
      {
        SurfaceBlockY[lz][lx] = kNoSurface;
        BottomBlockY[lz][lx] = kNoSurface;
        FluidId[lz][lx] = BLOCK_AIR;
      }
    }
  }

  bool HasSurface(int localX, int localZ) const
  {
    return SurfaceBlockY[localZ][localX] != kNoSurface;
  }
};

/// Shared by the cold and dirty drains in one map update.
class FluidSurfaceCpuBudget
{
public:
  static constexpr double kSyncBudgetMs = 8.0;
  static constexpr int kScanHeight =
      FluidSurfaceScanTuning::ScanUp + FluidSurfaceScanTuning::ScanDown + 1;
  static constexpr int kMaxReadsPerColumn = 2 * kScanHeight - 1;
  static constexpr double kEstimatePerReadMs = 0.0004;
  static constexpr double kColumnEstimateMs = kMaxReadsPerColumn * kEstimatePerReadMs;

  explicit FluidSurfaceCpuBudget(double allowanceMs = kSyncBudgetMs);
  bool TryStartColumn();
  bool TryStartMediumReads(int reads);
  int ColumnsStarted() const { return ColumnsStarted_; }

private:
  std::chrono::steady_clock::time_point Start_;
  double EstimateRemainingMs_;
  int ColumnsStarted_{0};
  int MediumReadsStarted_{0};
  bool TryDebit(double estimatedMs);
  bool SharedEstimateFits(int reads) const;
};

/// One resumable tile. Only a fully scanned and revalidated tile is returned.
class FluidSurfaceCpuBuild
{
public:
  const FluidSurfaceColumnSlice *Step(const UBlockWorld &world,
                                      const UBlockRegistry &registry,
                                      uint64_t worldEpoch, glm::ivec3 ground,
                                      int scanHintY, FluidSurfaceCpuBudget &budget,
                                      int maxColumns = CHUNK_SIZE * CHUNK_SIZE);
  std::optional<glm::ivec3> Ground() const;
  int ScanHintY() const { return Source_.ScanHintY; }
  int ScannedColumns() const { return NextColumn_; }
  void Reset() { Active_ = false; NextColumn_ = 0; }

private:
  static constexpr int kSections =
      (FluidSurfaceCpuBudget::kScanHeight + CHUNK_SIZE - 2) / CHUNK_SIZE + 1;
  struct Section
  {
    uint64_t Incarnation{};
    uint64_t BlockRevision{};
    bool Resident{};
    bool operator==(const Section &other) const;
  };
  struct Source
  {
    const UBlockWorld *World{};
    glm::ivec3 Ground{};
    uint64_t WorldEpoch{};
    uint64_t CatalogRevision{};
    int ScanHintY{};
    int MinY{};
    int MaxY{};
    std::array<Section, kSections> Sections{};
    bool operator==(const Source &other) const;
  };
  static Source CaptureSource(const UBlockWorld &world,
                              const UBlockRegistry &registry,
                              uint64_t worldEpoch, glm::ivec3 ground, int scanHintY);

  Source Source_{};
  FluidSurfaceColumnSlice Slice_;
  int NextColumn_{0};
  bool Active_{false};
};

enum class FluidSurfaceSliceState { Pending, Cached, Completed };

struct FluidSurfaceSliceStep
{
  FluidSurfaceSliceState State{FluidSurfaceSliceState::Pending};
  const FluidSurfaceColumnSlice *Slice{nullptr};
};

uint8_t FluidSurfaceIndexForBlock(BlockId id, const UBlockRegistry &registry);

FluidSurfaceColumnSlice
BuildFluidSurfaceColumnSlice(const UBlockWorld &world, UBlockRegistry &registry,
                             glm::ivec3 groundChunkCoord, int scanHintY,
                             bool allow_over_deadline = false);

/// Pack-hash cache hits (skip GPU scan and full rebuild when slice unchanged).
uint64_t FluidSurfacePackCacheHits();
void ResetFluidSurfacePackCacheHits();
/// Test / session reset for per-chunk pack reuse map.
/// Also bumps fluid pack world epoch so incomplete tiles cannot be reused.
void ResetFluidSurfacePackReuseCache();
/// A31: erase one column from the pack reuse map (content edit / invalidate).
void InvalidateFluidSurfacePackReuseEntry(glm::ivec3 groundChunkCoord);
/// A39 P4: true while deferred Pending awaits PreferGpu cold Install.
bool IsFluidPackPendingPreferGpuRetry(glm::ivec3 groundChunkCoord);
/// A31: drain ready fluid summary completions into the pack reuse cache.
int DrainFluidSummaryCompletionsIntoPackCache(int max_n = 4);

} // namespace cutum

#endif
