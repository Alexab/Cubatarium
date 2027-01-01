#ifndef CREATURETEXTURESTORAGE_H
#define CREATURETEXTURESTORAGE_H

#include "Creatures/Core/HumanAppearance.h"
#include "Render/Textures/VisualTexture.h"
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UAppearanceTextureCache;

class UCreatureTextureStorage
{
public:
  UCreatureTextureStorage();
  ~UCreatureTextureStorage();
  UCreatureTextureStorage(const UCreatureTextureStorage &) = delete;
  UCreatureTextureStorage &operator=(const UCreatureTextureStorage &) = delete;
  static std::shared_ptr<UCreatureTextureStorage> Create();
  bool LoadFromCreatureAndSkinRoots(const std::string &creaturesRoot, const std::string &skinsRoot,
                                   const std::vector<std::filesystem::path> &overlays = {});
  bool MergeCreatureRoot(const std::string &creaturesRoot);
  bool MergeSkinRoot(const std::string &skinsRoot);
  GLuint GetTexture(const std::string &assetKey) const;
  GLuint GetOrCreateCompositedTexture(const std::string &compositeKey,
                                      const std::filesystem::path &layersRoot,
                                      const HumanAppearance &look,
                                      const std::string &effectiveSkinId) const;
  size_t CompositedCount() const noexcept;
  size_t Count() const { return Textures.size(); }
  void Clear() noexcept;
  void SwapContents(UCreatureTextureStorage &other) noexcept;
  VisualTextureStorage InspectOwnedStorage() const noexcept;
  void InspectRenderImages(class RenderImageCensus &out) const;

private:
  using TextureTable = std::unordered_map<std::string, VisualTexture>;
  static bool IndexRoot(const std::filesystem::path &root, bool skins, TextureTable &out);
  bool MergeRoot(const std::string &root, bool skins);
  TextureTable Textures;
  mutable std::unique_ptr<UAppearanceTextureCache> CompositedCache;
  bool FactoryOwner{};
};

} // namespace cutum

#endif
