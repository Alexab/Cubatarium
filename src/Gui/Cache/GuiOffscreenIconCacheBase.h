#ifndef GUI_OFFSCREEN_ICON_CACHE_BASE_H
#define GUI_OFFSCREEN_ICON_CACHE_BASE_H

#include "Gui/Cache/IconWarmupQueue.h"
#include "Render/Textures/GlTextureOwner.h"
#include <cstddef>
#include <memory>
#include <string>

typedef unsigned int GLuint;

namespace cutum
{

class UInventoryIconService;

/// Shared disk-cache lookup/storage and warmup-batch helper base for offscreen
/// rendered inventory icon caches (`UCreatureIconCache`, `UObjectIconCache`).
class UGuiOffscreenIconCacheBase
{
protected:
  explicit UGuiOffscreenIconCacheBase(
      std::shared_ptr<UInventoryIconService> iconService = nullptr);
  ~UGuiOffscreenIconCacheBase() = default;

  bool TryLoadDiskCachedIcon(const char *kind, const std::string &id,
                             const std::string &variant,
                             const std::string &fingerprint, int iconSize,
                             GLuint &outTexture) const;
  void StoreDiskCachedIcon(const char *kind, const std::string &id,
                           const std::string &variant,
                           const std::string &fingerprint, int iconSize,
                           GLuint texture) const;
  void InvalidateDiskKind(const char *kind) const;
  void FlushDiskManifest() const;

  template <class Fn>
  size_t RunWarmupBatch(UGuiIconWarmupQueue &queue, size_t count, Fn &&fn,
                        bool flushOnlyWhenDone = false) const
  {
    size_t done = 0;
    while (done < count)
    {
      if (!queue.RunFront(fn))
      {
        break;
      }
      ++done;
    }
    if (!flushOnlyWhenDone || done > 0)
    {
      FlushDiskManifest();
    }
    return done;
  }

  template <class Map, class Key>
  static GLuint FindCachedTexture(const Map &cache, const Key &key)
  {
    const auto it = cache.find(key);
    return it != cache.end() ? it->second.Get() : 0;
  }

  template <class Map, class Key>
  static GLuint EmplaceTexture(Map &cache, const Key &key,
                               UGlTextureOwner texture)
  {
    return cache.try_emplace(key, std::move(texture)).first->second.Get();
  }

  std::shared_ptr<UInventoryIconService> IconService;
};

} // namespace cutum

#endif // GUI_OFFSCREEN_ICON_CACHE_BASE_H
