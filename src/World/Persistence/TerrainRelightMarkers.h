#pragma once

#include "Core/Memory/AllocationCountingResource.h"
#include "World/Chunks/ChunkDimensions.h"
#include "World/Math/GridMath.h"
#include "World/Streaming/ColumnRetirementOrder.h"
#include "World/Persistence/ColumnCountAdmissionState.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <map>
#include <optional>

namespace cutum
{
struct RelightColumnLess
{
  bool operator()(glm::ivec2 lhs, glm::ivec2 rhs) const noexcept
  {
    return lhs.x == rhs.x ? lhs.y < rhs.y : lhs.x < rhs.x;
  }
};

enum class RelightBandKind : uint8_t { Queued, DrawGate, FirstMesh };

class UTerrainRelightMarkers
{
public:
  UTerrainRelightMarkers() : Entries(&Memory) {}
  static constexpr size_t MarkerKindLimit() noexcept {return std::bitset<4>{}.size();}
  std::optional<uint64_t> AdmittedColumnsUpper() const noexcept {return Admissions.ColumnsUpper();}
  uint64_t AdmissionRevision() const noexcept {return Admissions.GetRevision();}
  void CertifyHistoryCeiling(uint64_t ceiling) noexcept
  {if(Entries.size()<=ceiling)Admissions.TightenAfterSweep(ceiling);}

  // Keys are column origins in block coordinates. Each band retains its own
  // interval while the entire column shares a single retirement turn.
  std::optional<glm::ivec2> FindBand(glm::ivec2 key, RelightBandKind kind) const
  {
    const auto it = Entries.find(key);
    if (it == Entries.end() || !(it->second.present & Bit(kind)))
      return std::nullopt;
    return it->second.bands[static_cast<std::size_t>(kind)];
  }

  std::optional<RelightBandKind> VisibleKind(glm::ivec2 key) const
  {
    const auto it = Entries.find(key);
    if (it == Entries.end())
      return std::nullopt;
    if (it->second.present & Bit(RelightBandKind::FirstMesh))
      return RelightBandKind::FirstMesh;
    if (it->second.present & Bit(RelightBandKind::DrawGate))
      return RelightBandKind::DrawGate;
    return std::nullopt;
  }

  glm::ivec2 &EnsureBand(glm::ivec2 key, RelightBandKind kind, glm::ivec2 initial)
  {
    auto &entry = GetOrCreate(key);
    auto &band = entry.bands[static_cast<std::size_t>(kind)];
    if (!(entry.present & Bit(kind)))
    {
      band = initial;
      entry.present |= Bit(kind);
      ++Markers;
    }
    return band;
  }

  void SetBand(glm::ivec2 key, RelightBandKind kind, glm::ivec2 band)
  {
    EnsureBand(key, kind, band) = band;
  }

  void MergeBand(glm::ivec2 key, RelightBandKind kind, glm::ivec2 band)
  {
    auto &stored = EnsureBand(key, kind, band);
    stored.x = std::min(stored.x, band.x);
    stored.y = std::max(stored.y, band.y);
  }

  void EraseBand(glm::ivec2 key, RelightBandKind kind) { EraseMarker(key, Bit(kind)); }

  bool HasBoundary(glm::ivec2 key) const
  {
    const auto it = Entries.find(key);
    return it != Entries.end() && (it->second.present & kBoundary);
  }

  void MarkBoundary(glm::ivec2 key)
  {
    auto &entry = GetOrCreate(key);
    if (!(entry.present & kBoundary))
    {
      entry.present |= kBoundary;
      ++Markers;
    }
  }

  void EraseBoundary(glm::ivec2 key) { EraseMarker(key, kBoundary); }

  std::size_t EraseColumn(glm::ivec2 key)
  {
    const auto it = Entries.find(key);
    if (it == Entries.end())
      return 0;
    const auto removed = CountBits(it->second.present);
    Markers -= removed;
    Retirement.Forget(it->second.retirement);
    Entries.erase(it);
    Admissions.Erased(Entries.empty());
    return removed;
  }

  std::size_t Count(glm::ivec2 key) const
  {
    const auto it = Entries.find(key);
    return it == Entries.end() ? 0 : CountBits(it->second.present);
  }
  std::size_t MarkerCount() const { return Markers; }
  std::size_t ColumnCount() const { return Entries.size(); }
  const ColumnHistoryWindow &GetHistoryWindow() const { return Retirement.GetHistoryWindow(); }
  void ResetHistoryWindow() { Retirement.ResetHistoryWindow(Entries.size()); }
  UAllocationCountingResource::Snapshot GetAllocationSnapshot() const
  {
    return Memory.GetSnapshot();
  }

  template <typename Visit> void VisitBoundaryKeys(Visit visit) const
  {
    for (const auto &[key, entry] : Entries)
      if (entry.present & kBoundary)
        visit(key);
  }

  void CollectRetirementKeys(std::size_t budget, std::vector<glm::ivec2> &keys)
  {
    Retirement.Collect(std::min(budget, Entries.size()), keys);
  }

  void Clear()
  {
    Retirement.Clear();
    Entries.clear();
    Markers = 0;
    Admissions.Cleared();
  }

private:
  static constexpr uint8_t kBoundary = 1u << 3;
  static uint8_t Bit(RelightBandKind kind) { return 1u << static_cast<unsigned>(kind); }
  static std::size_t CountBits(uint8_t present) { return std::bitset<4>(present).count(); }

  struct Entry
  {
    std::array<glm::ivec2, 3> bands{};
    uint8_t present{0};
    UColumnRetirementOrder::Link retirement;
  };

  Entry &GetOrCreate(glm::ivec2 key)
  {
    Admissions.BeforeInput(Entries.size(),Entries.find(key)==Entries.end()?1:0);
    auto [it, inserted] = Entries.try_emplace(key);
    if (inserted)
      Retirement.Append(it->second.retirement,
                        {FloorDiv(key.x, CHUNK_SIZE), FloorDiv(key.y, CHUNK_SIZE)},
                        Entries.size());
    return it->second;
  }

  void EraseMarker(glm::ivec2 key, uint8_t bit)
  {
    const auto it = Entries.find(key);
    if (it == Entries.end() || !(it->second.present & bit))
      return;
    it->second.present &= static_cast<uint8_t>(~bit);
    --Markers;
    if (it->second.present == 0)
    {
      Retirement.Forget(it->second.retirement);
      Entries.erase(it);
    }
    Admissions.Erased(Entries.empty());
  }

  UAllocationCountingResource Memory;
  std::pmr::map<glm::ivec2, Entry, RelightColumnLess> Entries;
  UColumnRetirementOrder Retirement;
  std::size_t Markers{0};
  static constexpr size_t NodeWidth() noexcept
  {
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    return sizeof(std::_Tree_node<typename decltype(Entries)::value_type, void *>);
#else
    return 0;
#endif
  }
  friend class UWorldPersistence;
  friend class UTerrainRelightQueue;
  ColumnCountAdmissionState Admissions;
};
} // namespace cutum
