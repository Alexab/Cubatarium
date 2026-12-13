#pragma once
#include "Core/Memory/NameStorageSource.h"
#include <array>

namespace cutum
{
// One desktop world. Definition catalogs and the library have their own
// live charges. The GPU source includes its base and definition storage.
struct CatalogWrapperCharge
{
  uint64_t revision{};
  uintptr_t identity{};
  size_t registry{},storages{},catalogs{},caches{};
  size_t merge{},gpu{},cacheUnit{},storageUnit{},independentBase{};
  size_t Total(size_t resources) const noexcept
  {
    if (!revision || !identity || !registry || !merge || !gpu || !cacheUnit || !storageUnit ||
        !storages || !catalogs || catalogs>storages || !caches || caches>2 ||
        caches>SIZE_MAX/cacheUnit || storages-1>SIZE_MAX/storageUnit) return 0;
    // Merge, library, CPU, GPU and one world registry, plus distinct children.
    NameStorageEnvelope count{5,true,false};
    for (auto part:{storages,catalogs,caches}) NameStorageAdd(count,part);
    if (count.overflow || count.requested!=resources) return 0;
    NameStorageEnvelope sum{registry,true,false};
    for (auto part:{merge,gpu,caches*cacheUnit,(storages-1)*storageUnit,independentBase})
      NameStorageAdd(sum,part);
    return sum.supported && !sum.overflow ? sum.requested : 0;
  }
};
}
