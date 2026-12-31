#pragma once
#include "Core/Memory/NameStorageSource.h"
#include <array>

namespace cutum
{
// Distinct storage at the idle boundary. The registry operation, current
// library payload, textures, and expired weak shells are separate terms.
struct LiveCatalogCharge
{
  size_t packs{},features{},refs{},factories{};
  size_t diagnostics{},registries{},images{};
  size_t prefabCount{},retiredCount{},prefabFactory{},retiredPayload{};
  size_t documents{},documentFactories{},libraryFactory{};
  bool known{};

  size_t Total() const noexcept
  {
    if (!known || !factories || !libraryFactory || !prefabFactory || retiredCount>SIZE_MAX-prefabCount ||
        prefabCount+retiredCount>SIZE_MAX/prefabFactory || (!retiredCount && retiredPayload) ||
        (documents && !documentFactories)) return 0;
    NameStorageEnvelope sum{(prefabCount+retiredCount)*prefabFactory,true,false};
    for (auto part:{packs,features,refs,factories,diagnostics,registries,images,
                    retiredPayload,documents,documentFactories,libraryFactory})
      NameStorageAdd(sum,part);
    return sum.supported && !sum.overflow ? sum.requested : 0;
  }
};
}
