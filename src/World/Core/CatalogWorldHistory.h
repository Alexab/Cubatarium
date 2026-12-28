#pragma once
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"

namespace cutum
{
// One synchronous desktop world, with no retained pointers or string copies.
// The two populator labels may outlive the setting from which they were copied.
struct CatalogWorldHistory
{
  enum Owner : size_t { Template, Generator, Streaming, Cooperative, Plan, Count };
  std::array<std::array<size_t,4>,Count> requests{};
  std::array<uintptr_t,Count> owners{};
  uintptr_t diagnostic{};
  uint64_t revision{},diagnosticRevision{};
  size_t worldBytes{},textUpper{};
  bool known{};

  bool Add(Owner owner,const void *identity,const RuntimeTextInputSourceSnapshot &source) noexcept
  {
    if (!identity || owners[owner] || !source.payload.supported || source.payload.overflow) return false;
    for (auto old:owners) if (old==reinterpret_cast<uintptr_t>(identity)) return false;
    const auto checked=ComposeRuntimeTextInputRequests(source.requests,true);
    if (checked.payload.overflow || checked.payload.requested!=source.payload.requested) return false;
    owners[owner]=reinterpret_cast<uintptr_t>(identity);
    requests[owner]=source.requests;
    // The four world bundles include both populator labels as a single
    // pair. Keep the aggregate as a conservative bound on any one bundle.
    if (source.payload.requested>SIZE_MAX-textUpper) return false;
    textUpper+=source.payload.requested;
    return true;
  }
  bool Same(const CatalogWorldHistory &b) const noexcept
  {
    return known && b.known && owners==b.owners && requests==b.requests &&
        diagnostic==b.diagnostic && diagnosticRevision==b.diagnosticRevision &&
        revision==b.revision && worldBytes==b.worldBytes && textUpper==b.textUpper;
  }
  static CatalogWorldHistory Read(const UWorld &world) noexcept;
};
}
