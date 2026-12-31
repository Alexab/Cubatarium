#include "Gui/Cache/GuiOffscreenIconCacheBase.h"
#include "Gui/Cache/InventoryIconService.h"

namespace cutum
{

UGuiOffscreenIconCacheBase::UGuiOffscreenIconCacheBase(
    std::shared_ptr<UInventoryIconService> iconService)
    : IconService(std::move(iconService))
{
}

bool UGuiOffscreenIconCacheBase::TryLoadDiskCachedIcon(
    const char *kind, const std::string &id, const std::string &variant,
    const std::string &fingerprint, int iconSize, GLuint &outTexture) const
{
  if (!IconService || fingerprint.empty())
  {
    return false;
  }
  return IconService->TryLoadIconTexture(kind, id, variant, fingerprint,
                                         iconSize, outTexture);
}

void UGuiOffscreenIconCacheBase::StoreDiskCachedIcon(
    const char *kind, const std::string &id, const std::string &variant,
    const std::string &fingerprint, int iconSize, GLuint texture) const
{
  if (IconService && !fingerprint.empty() && texture != 0)
  {
    IconService->StoreIconTexture(kind, id, variant, fingerprint, iconSize,
                                  texture);
  }
}

void UGuiOffscreenIconCacheBase::InvalidateDiskKind(const char *kind) const
{
  if (IconService)
  {
    IconService->InvalidateKind(kind);
  }
}

void UGuiOffscreenIconCacheBase::FlushDiskManifest() const
{
  if (IconService)
  {
    IconService->FlushManifest();
  }
}

} // namespace cutum
