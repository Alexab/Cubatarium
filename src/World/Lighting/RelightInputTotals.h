#pragma once

#include "World/Lighting/RelightCaptureInputDomain.h"
#include <array>

namespace cutum
{
// One contribution per physical owner, including a cancelled worker that
// still owns its capture. Caller serializes updates with owner transfers.
class RelightInputTotals
{
public:
  uint64_t Count() const noexcept { return CountValue; }
  void Join(const RelightInputTotals &other) noexcept
  {
    if (other.CountValue >= UINT64_MAX - CountValue)
    {
      Overflow = true;
      return;
    }
    CountValue += other.CountValue;
    Unknown += other.Unknown;
    Overflow |= other.Overflow;
    if (Overflow) return;
    for (auto field : Fields)
      if (!RelightCaptureInputDomain::Add(Sum.*field, other.Sum.*field, Sum.*field))
      {
        Overflow = true;
        return;
      }
  }
  std::optional<RelightCaptureInputDomain> Upper() const noexcept
  {
    if (Unknown || Overflow) return std::nullopt;
    auto result = Sum;
    result.known = true;
    return result;
  }

  void Retain(const RelightCaptureInputDomain &input) noexcept
  {
    ++CountValue;
    if (!input.known) { ++Unknown; return; }
    if (Overflow) return;
    for (auto field : Fields)
      if (!RelightCaptureInputDomain::Add(Sum.*field, input.*field, Sum.*field))
      {
        Overflow = true;
        return;
      }
  }

  void Release(const RelightCaptureInputDomain &input) noexcept
  {
    if (!CountValue) { Overflow = true; return; }
    if (!--CountValue) { *this = {}; return; }
    if (!input.known)
    {
      if (Unknown) --Unknown;
      else Overflow = true;
      return;
    }
    if (Overflow) return;
    for (auto field : Fields)
    {
      if (Sum.*field < input.*field) { Overflow = true; return; }
      Sum.*field -= input.*field;
    }
  }

private:
  using Domain = RelightCaptureInputDomain;
  inline static constexpr std::array<uint64_t Domain::*, 8> Fields{
      &Domain::positions, &Domain::air, &Domain::samples, &Domain::explicit_sections,
      &Domain::columns, &Domain::targets, &Domain::immediate_reads, &Domain::all_reads};
  Domain Sum;
  uint64_t CountValue{}, Unknown{};
  bool Overflow{};
};
}
