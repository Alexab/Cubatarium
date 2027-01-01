#pragma once

#include "Creatures/Visual/HumanAtlasCompositor.h"
#include "Render/Textures/VisualTexture.h"
#include <cstddef>
#include <filesystem>
#include <list>
#include <string>
#include <unordered_map>

namespace cutum
{

class RenderImageCensus;
struct StlSourceStorage;

/// LRU GPU cache for CPU-composited 256x256 modular human skin atlases.
/// Owned lazily by UCreatureTextureStorage and invalidated on resource reload.
class UAppearanceTextureCache
{
public:
  explicit UAppearanceTextureCache(size_t maxEntries = 128)
      : MaxEntries(maxEntries == 0 ? 1 : maxEntries)
  {
  }
  ~UAppearanceTextureCache();

  UAppearanceTextureCache(const UAppearanceTextureCache &) = delete;
  UAppearanceTextureCache &operator=(const UAppearanceTextureCache &) = delete;

  /// Returns an uploaded GL_TEXTURE_2D name for `compositeKey`, compositing
  /// and uploading on cache miss. Returns 0 on failure.
  GLuint GetOrCreate(const std::string &compositeKey,
                     const std::filesystem::path &layersRoot,
                     const HumanAppearance &look,
                     const std::string &effectiveSkinId);

  void Clear() noexcept;
  size_t Count() const noexcept { return Index.size(); }
  size_t TotalRgbaBytes() const noexcept;
  void InspectOwnedStorage(StlSourceStorage &table, StlSourceStorage &images,
                           size_t &imageCount) const noexcept;
  void InspectRenderImages(RenderImageCensus &out) const;

private:
  struct Entry
  {
    std::string Key;
    VisualTexture Texture;
  };

  size_t MaxEntries{128};
  std::list<Entry> Lru;
  std::unordered_map<std::string, std::list<Entry>::iterator> Index;
  UHumanAtlasLayerCache LayerCache;
};

} // namespace cutum
