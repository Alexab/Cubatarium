#include "App/ResourcePackSelectionUtil.h"

#include "App/Core.h"
#include "App/CoreDependencies.h"
#include "App/ResourcePackBootstrap.h"
#include <algorithm>

namespace cutum
{

ResourcePackSelection NormalizeResourcePackSelection(
    const ResourcePackBootstrapDeps &deps,
    const UResourcePackBootstrap &bootstrap,
    const ResourcePackSelection &requested)
{
  ResourcePackSelection selection = requested;
  selection.Primary = bootstrap.NormalizeEnabledPackIds(deps, selection.Primary);
  selection.Secondary =
      bootstrap.NormalizeEnabledPackIds(deps, selection.Secondary);
  if (selection.Primary.empty())
  {
    selection = deps.Core.GetDefaultResourcePackSelection();
    selection.Primary =
        bootstrap.NormalizeEnabledPackIds(deps, selection.Primary);
    selection.Secondary =
        bootstrap.NormalizeEnabledPackIds(deps, selection.Secondary);
  }
  if (!selection.Primary.empty() &&
      std::find(selection.Primary.begin(), selection.Primary.end(),
                selection.WorldgenOwner) == selection.Primary.end())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  return selection;
}

} // namespace cutum
