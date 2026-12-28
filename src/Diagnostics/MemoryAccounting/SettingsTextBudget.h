#pragma once
#include "Core/Memory/BufferAllocationBudget.h"
#include "Core/Memory/NameStorageSource.h"
#include "Diagnostics/MemoryAccounting/RuntimeSettingsText.h"
#include "Diagnostics/MemoryAccounting/GenerationTextStorage.h"
#include <string_view>

namespace cutum
{
// Fresh copies start at inline capacity. Charge each allocator request,
// including its own alignment overhead, independently of source reserve().
inline size_t FreshStringTextBound(std::string_view text) noexcept
{
  if (text.size() <= std::string{}.capacity()) return 0;
#ifdef _MSVC_STL_VERSION
  const size_t capacity = text.size() | size_t{15};
  if (capacity == SIZE_MAX) return SIZE_MAX;
  NameStorageEnvelope envelope{0,true,false};
  return NameStorageBufferRequest(capacity + 1, 1, envelope);
#else
  if (text.size() >= SIZE_MAX / 2) return SIZE_MAX;
  return 2 * (text.size() + 1);
#endif
}

inline size_t FreshSettingsTextBound(const ProceduralSettings &settings) noexcept
{
  size_t bytes = 0;
  for (const auto *text : {&settings.SeedText, &settings.WorldGenPackId, &settings.WorldGenPresetId})
    bytes = AddTextCapacityBytes(bytes, FreshStringTextBound(*text));
  return bytes;
}

// Charge a fresh settings/string copy before construction. Declare this
// before the copied value so destruction releases text before its credit.
class USettingsTextBudget
{
public:
  explicit USettingsTextBudget(size_t bytes) : Owner(ActiveBufferBudget),Bytes(bytes)
  {
    if (Bytes == SIZE_MAX) throw UBufferBudgetExceeded{};
    if (Owner.budget && Bytes) Owner.budget->Reserve(*Owner.job,Bytes);
    GenerationTextStorage::Temporary(Bytes,true);
  }
  explicit USettingsTextBudget(const ProceduralSettings &settings,std::string_view owner={})
      : USettingsTextBudget(AddTextCapacityBytes(FreshSettingsTextBound(settings),FreshStringTextBound(owner))) {}
  ~USettingsTextBudget()
  {
    GenerationTextStorage::Temporary(Bytes,false);
    if(Owner.budget && Bytes) Owner.budget->Release(*Owner.job,Bytes);
  }
  USettingsTextBudget(const USettingsTextBudget &)=delete;
  USettingsTextBudget &operator=(const USettingsTextBudget &)=delete;
private:
  BufferBudgetContext Owner;
  size_t Bytes{0};
};
} // namespace cutum
