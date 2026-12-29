#ifndef RESOURCEPACKSELECTIONUTIL_H
#define RESOURCEPACKSELECTIONUTIL_H

#include "ResourcePacks/ResourcePack.h"
#include "ResourcePacks/ResourcePackResolver.h"

namespace cutum
{

struct ResourcePackBootstrapDeps;
class UResourcePackBootstrap;

ResourcePackSelection NormalizeResourcePackSelection(
    const ResourcePackBootstrapDeps &deps,
    const UResourcePackBootstrap &bootstrap,
    const ResourcePackSelection &requested);

} // namespace cutum

#endif // RESOURCEPACKSELECTIONUTIL_H
