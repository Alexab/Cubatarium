#include "Core/Memory/StlSourceStorage.h"
#include "Creatures/Core/RoleAppearancePreset.h"
#include "Creatures/Visual/AppearanceTextureCache.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Test/Support/HeadlessGlContext.h"
#include "Test/TestSupport.h"
#include <filesystem>
#include <iostream>
#include <string>

using namespace cutum;

static constexpr cutum::test::FatalExpectations Expect{
    "appearance_texture_cache_test"};

int main()
{
  cutum::test::UScopedHeadlessGlContext gl;
  if (!gl.Init({3, 3, false, false, 32, 32, -1, -1,
                "Appearance texture cache test"}))
  {
    return 77;
  }

#ifdef CUBATARIUM_SOURCE_DIR
  const std::filesystem::path layersRoot =
      std::filesystem::path(CUBATARIUM_SOURCE_DIR) /
      "models/creatures/human/layers";
#else
  const std::filesystem::path layersRoot("models/creatures/human/layers");
#endif
  Expect(UHumanAtlasCompositor::HasModularLayers(layersRoot),
         "modular human layers directory exists");

  int exitCode = 0;
  try
  {
    UAppearanceTextureCache cache(/*maxEntries=*/3);
    const std::array<const char *, 4> roles = {
        "farmer", "hunter", "blacksmith", "trader"};
    std::array<HumanAppearance, 4> looks;
    std::array<std::string, 4> keys;
    for (size_t i = 0; i < 4; ++i)
    {
      looks[i] = RollAppearanceFromPreset(
          MakeBuiltinRoleAppearancePreset(roles[i]), 0x1000ULL + i * 73ULL);
      keys[i] = looks[i].TextureCompositeKey();
    }

    const GLuint t0 = cache.GetOrCreate(keys[0], layersRoot, looks[0], "");
    const GLuint t1 = cache.GetOrCreate(keys[1], layersRoot, looks[1], "");
    const GLuint t2 = cache.GetOrCreate(keys[2], layersRoot, looks[2], "");
    Expect(t0 != 0 && t1 != 0 && t2 != 0 && t0 != t1 && t1 != t2 && t0 != t2,
           "three distinct appearances upload three distinct GL textures");
    Expect(cache.Count() == 3, "cache holds 3 entries at capacity");

    // Touch t0 so t1 becomes the least-recently-used entry.
    const GLuint t0Hit = cache.GetOrCreate(keys[0], layersRoot, looks[0], "");
    Expect(t0Hit == t0, "cache hit returns exact existing GL texture");

    // Inserting a 4th appearance must evict t1 (LRU) while keeping t0 and t2.
    const GLuint t3 = cache.GetOrCreate(keys[3], layersRoot, looks[3], "");
    Expect(t3 != 0 && cache.Count() == 3,
           "4th upload keeps cache bounded to maxEntries=3");
    Expect(glIsTexture(t1) == GL_FALSE && glIsTexture(t0) == GL_TRUE &&
               glIsTexture(t2) == GL_TRUE && glIsTexture(t3) == GL_TRUE,
           "LRU eviction deletes evicted GL texture and keeps MRU textures");

    constexpr size_t kOneAtlasBytes =
        static_cast<size_t>(UHumanAtlasCompositor::kAtlasSize) *
        static_cast<size_t>(UHumanAtlasCompositor::kAtlasSize) * 4;
    Expect(cache.TotalRgbaBytes() == 3 * kOneAtlasBytes,
           "TotalRgbaBytes equals 3 * 256 * 256 * 4");

    // Verify OwnedStorage accounting matches RenderImageCensus driver query.
    StlSourceStorage table;
    StlSourceStorage images;
    size_t imageCount = 0;
    cache.InspectOwnedStorage(table, images, imageCount);
    Expect(imageCount == 3 && images.bytes.requested == 3 * kOneAtlasBytes &&
               table.bytes.requested > 0,
           "InspectOwnedStorage reports exact GPU RGBA bytes and CPU overhead");

    RenderImageCensus census;
    cache.InspectRenderImages(census);
    const auto observed = census.Read();
    Expect(observed.contextAvailable && !observed.failedQueries &&
               observed.images.size() == 3 &&
               observed.logicalBytes == cache.TotalRgbaBytes(),
           "InspectRenderImages matches actual resident OpenGL textures");

    cache.Clear();
    Expect(cache.Count() == 0 && cache.TotalRgbaBytes() == 0 &&
               glIsTexture(t0) == GL_FALSE && glIsTexture(t2) == GL_FALSE &&
               glIsTexture(t3) == GL_FALSE,
           "Clear releases all GPU textures and zeroes accounted bytes");
  }
  catch (const std::exception &e)
  {
    std::cerr << "appearance_texture_cache_test: " << e.what() << '\n';
    exitCode = 1;
  }

  gl.Reset();
  if (exitCode == 0)
    std::cout << "appearance_texture_cache_test: OK\n";
  return exitCode;
}
