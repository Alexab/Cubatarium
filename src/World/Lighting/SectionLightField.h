#pragma once

#include "World/Chunks/ChunkDimensions.h"
#include "World/Lighting/SectionLightVolume.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>

namespace cutum
{
struct RelightComputeResult;
class UBlockWorld;
class UChunk;
class UChunkManager;

enum class LightDomain
{
  Sky,
  Block
};
enum class LightCalculationState
{
  Missing,
  Transient,
  Complete
};

/// Main-thread owned light resource. Geometry residency is a separate lifetime.
/// A copy is a detached byte snapshot with a fresh resource identity and no
/// calculation authority. Only world installation can grant that authority.
class SectionLightField
{
public:
  SectionLightField() = default;
  SectionLightField(const SectionLightField &other) { *this = other; }
  SectionLightField &operator=(const SectionLightField &other)
  {
    if (this == &other)
      return *this;
    LightData = other.LightData;
    PaddedLight = other.PaddedLight;
    PaddedDomains = other.PaddedDomains;
    LightFieldRevision = other.LightFieldRevision;
    StoredLightRevision = other.StoredLightRevision;
    SkyLightRevision = other.SkyLightRevision;
    BlockLightRevision = other.BlockLightRevision;
    Incarnation = NextIncarnation.fetch_add(1, std::memory_order_relaxed);
    LightProofs = {};
    HaloSigCache = other.HaloSigCache;
    return *this;
  }
  const std::array<uint8_t, CHUNK_VOLUME> &GetData() const { return LightData; }
  uint64_t GetIncarnation() const { return Incarnation; }
  uint64_t GetRevision() const { return LightFieldRevision; }
  uint64_t GetSkyRevision() const { return SkyLightRevision; }
  uint64_t GetBlockRevision() const { return BlockLightRevision; }

  std::shared_ptr<const SectionLightVolume> GetPaddedData() const
  {
    return PaddedLight;
  }
  uint8_t GetPaddedDomains() const { return PaddedDomains; }

  // Quiescent owner-thread diagnostic. Include stale proofs too: validity
  // checks do not change the lifetime of their immutable input owners.
  template<class Inspector> void InspectCatalogRoots(Inspector &out) const
  {for(const auto &proof:LightProofs)out.RelightResult(proof.input);}

private:
  friend struct AsyncIoStorageInspector;
  friend class UBlockWorld;
  friend class UChunk;
  friend class UChunkManager;
  // Merge eight packed cells at a time. Each set bit in the result marks
  // a change in that channel somewhere in the span. memcpy permits unaligned
  // rows in the padded volume without aliasing the byte arrays as words.
  template <size_t Count>
  static uint64_t MergeCells(uint8_t *dst, const uint8_t *src, uint64_t mask)
  {
    static_assert(Count % sizeof(uint64_t) == 0);
    uint64_t changed = 0;
    for (size_t i = 0; i < Count; i += sizeof(uint64_t))
    {
      uint64_t before, incoming;
      std::memcpy(&before, dst + i, sizeof(before));
      std::memcpy(&incoming, src + i, sizeof(incoming));
      const uint64_t delta = (before ^ incoming) & mask;
      changed |= delta;
      const uint64_t next = before ^ delta;
      std::memcpy(dst + i, &next, sizeof(next));
    }
    return changed;
  }

  bool ReplaceComputedVolume(const SectionLightVolume &volume, bool sky,
                             bool block, std::shared_ptr<SectionLightVolume> merged = {})
  {
    constexpr uint64_t sky_bits = 0x0f0f0f0f0f0f0f0fULL;
    constexpr uint64_t block_bits = ~sky_bits;
    const uint64_t mask = (sky ? sky_bits : 0) | (block ? block_bits : 0);
    if (!mask)
      return false;
    if (!merged)
      merged = std::make_shared<SectionLightVolume>();
    if (PaddedLight)
      *merged = *PaddedLight;
    const uint64_t padded_delta = MergeCells<SectionLightVolume::CellCount>(
        merged->cells.data(), volume.cells.data(), mask);
    uint64_t stored_delta = 0;
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int y = 0; y < CHUNK_SIZE; ++y)
        stored_delta |= MergeCells<CHUNK_SIZE>(
            LightData.data() + CHUNK_SIZE * (y + CHUNK_SIZE * z),
            volume.cells.data() + SectionLightVolume::Index(0, y, z), mask);

    const uint64_t delta = stored_delta | padded_delta;
    const bool sky_changed = (delta & sky_bits) || (sky && !(PaddedDomains & 1));
    const bool block_changed = (delta & block_bits) || (block && !(PaddedDomains & 2));
    if (!sky_changed && !block_changed)
      return false;
    StoredLightRevision += stored_delta != 0;
    PaddedLight = std::move(merged);
    PaddedDomains |= (sky ? 1 : 0) | (block ? 2 : 0);
    ++LightFieldRevision;
    SkyLightRevision += sky_changed;
    BlockLightRevision += block_changed;
    return true;
  }
  void InvalidatePaddedDomains(bool sky, bool block)
  {
    PaddedDomains &= ~((sky ? 1 : 0) | (block ? 2 : 0));
  }
  bool Replace(const std::array<uint8_t, CHUNK_VOLUME> &data)
  {
    bool sky_changed = false, block_changed = false;
    for (size_t i = 0; i < data.size(); ++i)
    {
      sky_changed |= (data[i] & 0x0f) != (LightData[i] & 0x0f);
      block_changed |= (data[i] & 0xf0) != (LightData[i] & 0xf0);
    }
    if (!sky_changed && !block_changed)
      return false;
    InvalidatePaddedDomains(sky_changed, block_changed);
    LightData = data;
    ++StoredLightRevision;
    ++LightFieldRevision;
    SkyLightRevision += sky_changed;
    BlockLightRevision += block_changed;
    return true;
  }
  struct LightDomainProof
  {
    std::shared_ptr<const RelightComputeResult> input;
    std::shared_ptr<const void> owner;
    uint64_t incarnation{0};
    uint64_t field_revision{0};
    bool padded_installed{false};
  };
  std::array<LightDomainProof, 2> LightProofs;
  struct HaloSignatureMemo
  {
    mutable std::mutex Mutex;
    bool Valid[27]{};
    uint64_t Incarnation[27]{};
    uint64_t LightRev[27]{};
    uint64_t Sig[27]{};
    HaloSignatureMemo() = default;
    HaloSignatureMemo(const HaloSignatureMemo &) {}
    HaloSignatureMemo &operator=(const HaloSignatureMemo &)
    {
      for (bool &v : Valid)
        v = false;
      return *this;
    }
  };
  mutable HaloSignatureMemo HaloSigCache;
  std::array<uint8_t, CHUNK_VOLUME> LightData{};
  std::shared_ptr<const SectionLightVolume> PaddedLight;
  uint8_t PaddedDomains{0};
  // Save codecs write LightData only. Halo changes and renewed sampling
  // authority still invalidate render consumers through LightFieldRevision.
  uint64_t StoredLightRevision{0};
  uint64_t LightFieldRevision{0};
  uint64_t SkyLightRevision{0};
  uint64_t BlockLightRevision{0};
  inline static std::atomic<uint64_t> NextIncarnation{1};
  uint64_t Incarnation{NextIncarnation.fetch_add(1, std::memory_order_relaxed)};
};
} // namespace cutum
