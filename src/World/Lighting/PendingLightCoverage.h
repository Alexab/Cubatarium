#pragma once

#include "World/Chunks/ChunkDimensions.h"
#include "World/Math/WorldVerticalProfile.h"
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace cutum
{
/// Durable section obligations. Queue membership and mesh publication are not
/// evidence of completion. Call Reconcile only with a current input proof.
class PendingLightCoverage
{
public:
  using SectionMask = uint32_t;

  // Scheduling adapters use the envelope. The mask keeps gaps exact.
  int min_y{0};
  int max_y{0};

  SectionMask Request(int first_y, int last_y)
  {
    return RequestIf(first_y, last_y, [](int) { return true; });
  }

  template <typename NeedsWork>
  SectionMask RequestIf(int first_y, int last_y, NeedsWork needs_work)
  {
    if (last_y < first_y)
      return 0;
    const int first = FloorDiv(first_y, CHUNK_SIZE);
    const int last = FloorDiv(last_y, CHUNK_SIZE);
    if (first < kFirstSection || last > kLastSection)
      throw std::out_of_range("pending light range exceeds the supported world profile");

    SectionMask added = 0;
    for (int cy = first; cy <= last; ++cy)
    {
      const auto bit = SectionBit(cy);
      if (!(Sections & bit) && needs_work(cy))
        added |= bit;
    }
    Sections |= added;
    UpdateEnvelope();
    return added;
  }

  template <typename CurrentProof> std::size_t Reconcile(CurrentProof proof)
  {
    SectionMask completed = 0;
    VisitPendingSections([&](int cy) {
      if (proof(cy))
        completed |= SectionBit(cy);
    });
    Sections &= ~completed;
    UpdateEnvelope();
    return CountSections(completed);
  }

  // Only exact, non-clippable queue work can own the entire remaining debt.
  bool IsOwnedByBand(bool exact, bool defined, int first_y, int last_y) const
  {
    return !Empty() && exact && defined && first_y <= min_y && last_y >= max_y;
  }

  bool Contains(int cy) const
  {
    return cy >= kFirstSection && cy <= kLastSection && (Sections & SectionBit(cy));
  }
  bool Empty() const { return Sections == 0; }
  std::size_t Size() const { return CountSections(Sections); }

  static std::size_t CountSections(SectionMask sections)
  {
    return std::bitset<kMaskBits>(sections).count();
  }

  template <typename Visit> static void VisitSections(SectionMask sections, Visit visit)
  {
    for (int cy = kFirstSection; sections != 0; ++cy, sections >>= 1)
    {
      if (sections & 1u)
        visit(cy);
    }
  }

  template <typename Visit> void VisitPendingSections(Visit visit) const
  {
    VisitSections(Sections, visit);
  }

private:
  // World creation and loading normalize heights to these inclusive bounds.
  static_assert(kDefaultWorldMinY % CHUNK_SIZE == 0);
  static constexpr int kFirstSection = kDefaultWorldMinY / CHUNK_SIZE;
  static constexpr int kLastSection = kDefaultWorldMaxY / CHUNK_SIZE;
  static constexpr int kMaskBits = 32;
  static_assert(kLastSection - kFirstSection + 1 <= kMaskBits);

  static SectionMask SectionBit(int cy)
  {
    return SectionMask{1} << (cy - kFirstSection);
  }
  void UpdateEnvelope()
  {
    if (Empty())
    {
      min_y = max_y = 0;
      return;
    }
    int first = kFirstSection;
    while (!Contains(first))
      ++first;
    int last = kLastSection;
    while (!Contains(last))
      --last;
    min_y = first * CHUNK_SIZE;
    max_y = (last + 1) * CHUNK_SIZE - 1;
  }
  SectionMask Sections{0};
};
} // namespace cutum
