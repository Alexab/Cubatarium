#ifndef LAUNCHER_CATALOG_HOOKS_H
#define LAUNCHER_CATALOG_HOOKS_H

namespace cutum
{

struct CatalogApplyEntry;

bool LauncherResourcesCurrent(const void *source,
                              const CatalogApplyEntry &entry);
bool ReadLauncherCatalog(const void *source, CatalogApplyEntry &entry);

} // namespace cutum

#endif
