#include "Creatures/Visual/AppearanceTextureCache.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Textures/VisualTextureUpload.h"

namespace cutum
{

UAppearanceTextureCache::~UAppearanceTextureCache()
{
  // Release texture names without invoking GL during teardown if context died.
  for (auto &entry : Lru)
    entry.Texture.Name.Release();
}

GLuint UAppearanceTextureCache::GetOrCreate(
    const std::string &compositeKey, const std::filesystem::path &layersRoot,
    const HumanAppearance &look, const std::string &effectiveSkinId)
{
  if (compositeKey.empty() || layersRoot.empty())
    return 0;

  if (const auto it = Index.find(compositeKey); it != Index.end())
  {
    Lru.splice(Lru.begin(), Lru, it->second);
    return it->second->Texture.Name.Get();
  }

  const HumanAtlasCompositeResult composed = UHumanAtlasCompositor::Composite(
      layersRoot, look, effectiveSkinId, &LayerCache);
  if (!composed.Valid || composed.Pixels.empty())
    return 0;

  VisualTextureResult uploaded = UploadVisualTexture(
      composed.Pixels.data(), composed.Width, composed.Height,
      VisualTextureSampling::Nearest);
  if (uploaded.Retry || !uploaded.Image.Name.Get())
    return 0;

  while (Index.size() >= MaxEntries && !Lru.empty())
  {
    Index.erase(Lru.back().Key);
    Lru.pop_back();
  }

  Lru.push_front(Entry{compositeKey, std::move(uploaded.Image)});
  Index[compositeKey] = Lru.begin();
  return Lru.front().Texture.Name.Get();
}

void UAppearanceTextureCache::Clear() noexcept
{
  Index.clear();
  Lru.clear();
  LayerCache.Clear();
}

size_t UAppearanceTextureCache::TotalRgbaBytes() const noexcept
{
  size_t total = 0;
  for (const auto &entry : Lru)
    total += entry.Texture.RgbaBytes;
  return total;
}

void UAppearanceTextureCache::InspectOwnedStorage(
    StlSourceStorage &table, StlSourceStorage &images,
    size_t &imageCount) const noexcept
{
  table.Add(sizeof(*this));
  table.Hash(Index);
  for (const auto &entry : Lru)
  {
    table.Add(sizeof(Entry) + 2 * sizeof(void *));
    table.Text(entry.Key);
    images.Add(entry.Texture.RgbaBytes);
    images.bytes.supported &=
        entry.Texture.Name.IsOwned() && entry.Texture.RgbaBytes > 0;
  }
  table.Add(LayerCache.TotalPixelBytes());
  imageCount += Lru.size();
}

void UAppearanceTextureCache::InspectRenderImages(RenderImageCensus &out) const
{
  for (const auto &entry : Lru)
    out.Add(RenderImageRole::CreatureTexture, GL_TEXTURE_2D,
            entry.Texture.Name.Get());
}

} // namespace cutum
