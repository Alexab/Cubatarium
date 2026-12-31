#pragma once
#include "Core/Memory/GenerationAllocator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cutum
{

/// Stable identifier stored in pack data. Handles are temporary indices into
/// the immutable registry snapshot that produced them.
using BiomeKey = std::string;

// Runtime assignments alias a key in an immutable registry (or the fixed
// builtin table). The shared owner keeps escaped samples valid after reload.
class BiomeKeyRef
{
  std::shared_ptr<const BiomeKey> Key;

public:
  BiomeKeyRef() = default;
  explicit BiomeKeyRef(std::shared_ptr<const BiomeKey> key) noexcept
      : Key(std::move(key))
  {
  }
  const std::shared_ptr<const BiomeKey> &OwnerForCensus() const noexcept
  {
    return Key;
  }
  const BiomeKey &Get() const noexcept
  {
    static const BiomeKey empty;
    return Key ? *Key : empty;
  }
  operator const BiomeKey &() const noexcept { return Get(); }
  bool empty() const noexcept { return Get().empty(); }
  const char *data() const noexcept { return Get().data(); }
  size_t size() const noexcept { return Get().size(); }
  friend bool operator==(const BiomeKeyRef &a, const BiomeKeyRef &b)
  {
    return a.Get() == b.Get();
  }
  friend bool operator!=(const BiomeKeyRef &a, const BiomeKeyRef &b)
  {
    return !(a == b);
  }
  friend bool operator==(const BiomeKeyRef &a, std::string_view b)
  {
    return std::string_view(a.Get()) == b;
  }
  friend bool operator==(std::string_view a, const BiomeKeyRef &b)
  {
    return b == a;
  }
  friend bool operator!=(const BiomeKeyRef &a, std::string_view b)
  {
    return !(a == b);
  }
  friend bool operator!=(std::string_view a, const BiomeKeyRef &b)
  {
    return !(b == a);
  }
};

struct BiomeHandle
{
  uint32_t index{std::numeric_limits<uint32_t>::max()};
  bool IsValid() const
  {
    return index != std::numeric_limits<uint32_t>::max();
  }
  friend bool operator==(BiomeHandle a, BiomeHandle b)
  {
    return a.index == b.index;
  }
  friend bool operator!=(BiomeHandle a, BiomeHandle b) { return !(a == b); }
};

struct BiomeBlendEntry
{
  BiomeHandle biome;
  float weight{0.0f};
};

/// Inline small-buffer storage for up to 16 biome blend entries (zero heap
/// allocations on the hot terrain sampling path), spilling to a budgeted
/// GenerationVector only when >16 distinct biomes overlap in one column.
class UBiomeBlendEntryList
{
public:
  static constexpr size_t kInlineCapacity = 16;

  UBiomeBlendEntryList() = default;
  UBiomeBlendEntryList(const UBiomeBlendEntryList &) = default;
  UBiomeBlendEntryList &operator=(const UBiomeBlendEntryList &) = default;

  UBiomeBlendEntryList(UBiomeBlendEntryList &&other) noexcept
      : InlineData(other.InlineData), InlineCount(other.InlineCount),
        UseOverflow(other.UseOverflow), Overflow(std::move(other.Overflow))
  {
    other.InlineCount = 0;
  }

  UBiomeBlendEntryList &operator=(UBiomeBlendEntryList &&other) noexcept
  {
    if (this == &other)
    {
      return *this;
    }
    InlineData = other.InlineData;
    InlineCount = other.InlineCount;
    UseOverflow = other.UseOverflow;
    Overflow = std::move(other.Overflow);
    other.InlineCount = 0;
    return *this;
  }

  BiomeBlendEntry *begin() noexcept
  {
    return UseOverflow ? Overflow.data() : InlineData.data();
  }
  BiomeBlendEntry *end() noexcept { return begin() + size(); }
  const BiomeBlendEntry *begin() const noexcept
  {
    return UseOverflow ? Overflow.data() : InlineData.data();
  }
  const BiomeBlendEntry *end() const noexcept { return begin() + size(); }

  BiomeBlendEntry *data() noexcept { return begin(); }
  const BiomeBlendEntry *data() const noexcept { return begin(); }

  size_t size() const noexcept
  {
    return UseOverflow ? Overflow.size() : static_cast<size_t>(InlineCount);
  }
  bool empty() const noexcept { return size() == 0; }
  size_t capacity() const noexcept
  {
    return UseOverflow ? Overflow.capacity() : kInlineCapacity;
  }
  size_t HeapCapacity() const noexcept
  {
    return UseOverflow ? Overflow.capacity() : 0;
  }

  BiomeBlendEntry &operator[](size_t i) noexcept { return begin()[i]; }
  const BiomeBlendEntry &operator[](size_t i) const noexcept
  {
    return begin()[i];
  }

  void clear() noexcept
  {
    if (UseOverflow)
    {
      Overflow.clear();
    }
    InlineCount = 0;
  }

  void reserve(size_t count)
  {
    if (count <= kInlineCapacity && !UseOverflow)
    {
      return;
    }
    if (!UseOverflow)
    {
      PromoteToOverflow(count);
    }
    else
    {
      Overflow.reserve(count);
    }
  }

  void push_back(const BiomeBlendEntry &entry)
  {
    if (!UseOverflow)
    {
      if (InlineCount < kInlineCapacity)
      {
        InlineData[InlineCount++] = entry;
        return;
      }
      PromoteToOverflow(kInlineCapacity * 2);
    }
    Overflow.push_back(entry);
  }

  BiomeBlendEntry *erase(BiomeBlendEntry *pos)
  {
    if (UseOverflow)
    {
      const auto offset = pos - Overflow.data();
      auto it = Overflow.erase(Overflow.begin() + offset);
      return Overflow.data() + (it - Overflow.begin());
    }
    const size_t idx = static_cast<size_t>(pos - InlineData.data());
    if (idx < InlineCount)
    {
      for (size_t i = idx + 1; i < InlineCount; ++i)
      {
        InlineData[i - 1] = InlineData[i];
      }
      --InlineCount;
    }
    return InlineData.data() + idx;
  }

  BiomeBlendEntry *erase(BiomeBlendEntry *first, BiomeBlendEntry *last)
  {
    if (UseOverflow)
    {
      const auto f = first - Overflow.data();
      const auto l = last - Overflow.data();
      auto it = Overflow.erase(Overflow.begin() + f, Overflow.begin() + l);
      return Overflow.data() + (it - Overflow.begin());
    }
    const size_t f = static_cast<size_t>(first - InlineData.data());
    const size_t l = static_cast<size_t>(last - InlineData.data());
    if (l > f && l <= InlineCount)
    {
      const size_t tail = InlineCount - l;
      for (size_t i = 0; i < tail; ++i)
      {
        InlineData[f + i] = InlineData[l + i];
      }
      InlineCount = static_cast<uint8_t>(InlineCount - (l - f));
    }
    return InlineData.data() + f;
  }

private:
  void PromoteToOverflow(size_t targetCapacity)
  {
    Overflow.clear();
    Overflow.reserve(
        std::max<size_t>(targetCapacity, static_cast<size_t>(InlineCount)));
    for (uint8_t i = 0; i < InlineCount; ++i)
    {
      Overflow.push_back(InlineData[i]);
    }
    UseOverflow = true;
    InlineCount = 0;
  }

  std::array<BiomeBlendEntry, kInlineCapacity> InlineData{};
  uint8_t InlineCount{0};
  bool UseOverflow{false};
  GenerationVector<BiomeBlendEntry> Overflow;
};

struct BiomeBlend
{
  UBiomeBlendEntryList entries;

  float Weight(BiomeHandle handle) const
  {
    for (const BiomeBlendEntry &entry : entries)
    {
      if (entry.biome == handle)
      {
        return entry.weight;
      }
    }
    return 0.0f;
  }

  void AddWeight(BiomeHandle handle, float weight)
  {
    if (!handle.IsValid() || !std::isfinite(weight) || !(weight > 0.0f))
    {
      return;
    }
    for (BiomeBlendEntry &entry : entries)
    {
      if (entry.biome == handle)
      {
        entry.weight += weight;
        return;
      }
    }
    entries.push_back({handle, weight});
  }

  void SetWeight(BiomeHandle handle, float weight)
  {
    for (auto it = entries.begin(); it != entries.end(); ++it)
    {
      if (it->biome == handle)
      {
        if (std::isfinite(weight) && weight > 0.0f)
        {
          it->weight = weight;
        }
        else
        {
          entries.erase(it);
        }
        return;
      }
    }
    if (std::isfinite(weight) && weight > 0.0f)
    {
      AddWeight(handle, weight);
    }
  }

  float TotalWeight() const
  {
    float total = 0.0f;
    for (const BiomeBlendEntry &entry : entries)
    {
      total += entry.weight;
    }
    return total;
  }

  void Normalize()
  {
    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [](const BiomeBlendEntry &entry)
                                 {
                                   return !entry.biome.IsValid() ||
                                          !std::isfinite(entry.weight) ||
                                          !(entry.weight > 0.0f);
                                 }),
                  entries.end());
    const float total = TotalWeight();
    if (std::isfinite(total) && total > 0.0f)
    {
      for (BiomeBlendEntry &entry : entries)
      {
        entry.weight /= total;
      }
    }
    std::sort(entries.begin(), entries.end(),
              [](const BiomeBlendEntry &a, const BiomeBlendEntry &b)
              { return a.biome.index < b.biome.index; });
  }
};

} // namespace cutum
