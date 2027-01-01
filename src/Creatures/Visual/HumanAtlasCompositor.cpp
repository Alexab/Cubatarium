#include "Creatures/Visual/HumanAtlasCompositor.h"
#include "ThirdParty/stb_image.h"
#include <algorithm>
#include <cstdio>
#include <memory>

namespace cutum
{
namespace
{

constexpr int kShadeNeutral = 200;

bool DecodePngFile(const std::filesystem::path &path, DecodedLayerRgba &out)
{
  out = {};
  int w = 0, h = 0, ch = 0;
  std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(nullptr,
                                                              stbi_image_free);
  {
#if defined(_WIN32)
    auto *fp = _wfopen(path.c_str(), L"rb");
#else
    auto *fp = std::fopen(path.c_str(), "rb");
#endif
    const std::unique_ptr<std::FILE, decltype(&std::fclose)> file(fp,
                                                                  std::fclose);
    if (!file)
      return false;
    pixels.reset(stbi_load_from_file(file.get(), &w, &h, &ch, 4));
  }
  if (!pixels || w <= 0 || h <= 0)
    return false;
  out.Width = w;
  out.Height = h;
  const size_t bytes =
      static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
  out.Pixels.assign(pixels.get(), pixels.get() + bytes);
  return true;
}

inline uint8_t MulShade(uint8_t shade, uint8_t tint) noexcept
{
  const int v = (static_cast<int>(shade) * static_cast<int>(tint) +
                 (kShadeNeutral / 2)) /
                kShadeNeutral;
  return static_cast<uint8_t>(std::clamp(v, 0, 255));
}

void BlitLayer(std::vector<uint8_t> &dst, int dstW, int dstH,
               const DecodedLayerRgba *src,
               const std::array<uint8_t, 3> *tint) noexcept
{
  if (!src || src->Width != dstW || src->Height != dstH ||
      src->Pixels.size() != dst.size())
  {
    return;
  }
  const size_t pixelCount = static_cast<size_t>(dstW) * static_cast<size_t>(dstH);
  const uint8_t *s = src->Pixels.data();
  uint8_t *d = dst.data();
  for (size_t i = 0; i < pixelCount; ++i)
  {
    const size_t idx = i * 4u;
    const uint8_t sa = s[idx + 3];
    if (sa == 0)
      continue;
    const uint8_t sr = tint ? MulShade(s[idx + 0], (*tint)[0]) : s[idx + 0];
    const uint8_t sg = tint ? MulShade(s[idx + 1], (*tint)[1]) : s[idx + 1];
    const uint8_t sb = tint ? MulShade(s[idx + 2], (*tint)[2]) : s[idx + 2];
    if (sa == 255 || d[idx + 3] == 0)
    {
      d[idx + 0] = sr;
      d[idx + 1] = sg;
      d[idx + 2] = sb;
      d[idx + 3] = sa;
    }
    else
    {
      const int invA = 255 - static_cast<int>(sa);
      d[idx + 0] = static_cast<uint8_t>(
          (static_cast<int>(sr) * sa + static_cast<int>(d[idx + 0]) * invA + 127) / 255);
      d[idx + 1] = static_cast<uint8_t>(
          (static_cast<int>(sg) * sa + static_cast<int>(d[idx + 1]) * invA + 127) / 255);
      d[idx + 2] = static_cast<uint8_t>(
          (static_cast<int>(sb) * sa + static_cast<int>(d[idx + 2]) * invA + 127) / 255);
      d[idx + 3] = static_cast<uint8_t>(
          std::min(255, static_cast<int>(sa) +
                            (static_cast<int>(d[idx + 3]) * invA + 127) / 255));
    }
  }
}

struct DefaultSkinOutfit
{
  std::string topId;
  std::array<uint8_t, 3> topPrimary;
  std::array<uint8_t, 3> topAccent;
  std::string bottomId;
  std::array<uint8_t, 3> bottomColor;
  std::string footwearId;
  std::array<uint8_t, 3> footwearColor;
  std::string outerwearId;
  std::array<uint8_t, 3> outerwearColor;
};

DefaultSkinOutfit DefaultsForSkin(const std::string &skinId)
{
  if (skinId == "human_guard")
  {
    return {"brigandine",
            {82, 94, 118},
            {186, 168, 120},
            "reinforced",
            {56, 62, 76},
            "heavy_boots",
            {44, 42, 46},
            "belt",
            {78, 60, 44}};
  }
  if (skinId == "human_adventurer")
  {
    return {"vest",
            {124, 88, 52},
            {210, 190, 145},
            "trousers",
            {64, 76, 64},
            "boots",
            {74, 54, 38},
            "belt",
            {92, 66, 42}};
  }
  return {"tunic",
          {98, 114, 96},
          {196, 174, 134},
          "trousers",
          {74, 78, 86},
          "boots",
          {78, 56, 40},
          "none",
          {92, 68, 44}};
}

} // namespace

const DecodedLayerRgba *
UHumanAtlasLayerCache::LoadLayer(const std::filesystem::path &path)
{
  const std::string key = path.generic_string();
  if (const auto it = Index.find(key); it != Index.end())
  {
    Lru.splice(Lru.begin(), Lru, it->second);
    return it->second->Data.Pixels.empty() ? nullptr : &it->second->Data;
  }
  while (Index.size() >= kMaxCachedLayers && !Lru.empty())
  {
    Index.erase(Lru.back().Key);
    Lru.pop_back();
  }
  DecodedLayerRgba decoded;
  DecodePngFile(path, decoded);
  Lru.push_front(Entry{key, std::move(decoded)});
  Index[key] = Lru.begin();
  return Lru.front().Data.Pixels.empty() ? nullptr : &Lru.front().Data;
}

size_t UHumanAtlasLayerCache::TotalPixelBytes() const noexcept
{
  size_t bytes = 0;
  for (const auto &entry : Lru)
    bytes += entry.Data.Pixels.capacity();
  return bytes;
}

std::array<uint8_t, 3>
UHumanAtlasCompositor::ResolveSkinToneRgb(const std::string &id)
{
  if (id == "porcelain") return {244, 212, 194};
  if (id == "fair")      return {232, 188, 158};
  if (id == "light")     return {216, 166, 130};
  if (id == "warm")      return {202, 148, 108};
  if (id == "olive")     return {184, 138, 98};
  if (id == "tan")       return {166, 114, 76};
  if (id == "brown")     return {132, 86, 56};
  if (id == "deep")      return {94, 58, 38};
  return {216, 166, 130};
}

std::array<uint8_t, 3>
UHumanAtlasCompositor::ResolveEyeColorRgb(const std::string &id)
{
  if (id == "hazel") return {68, 96, 76};
  if (id == "brown") return {92, 62, 42};
  if (id == "blue")  return {58, 108, 158};
  if (id == "green") return {58, 128, 76};
  if (id == "gray")  return {104, 114, 124};
  if (id == "amber") return {168, 116, 44};
  return {68, 96, 76};
}

std::array<uint8_t, 3>
UHumanAtlasCompositor::ResolveHairColorRgb(const std::string &id)
{
  if (id == "black")    return {35, 31, 33};
  if (id == "chestnut") return {78, 46, 31};
  if (id == "brown")    return {113, 82, 53};
  if (id == "blond")    return {205, 174, 102};
  if (id == "ginger")   return {159, 73, 34};
  if (id == "auburn")   return {128, 52, 36};
  if (id == "gray")     return {138, 140, 146};
  if (id == "white")    return {216, 214, 210};
  return {78, 46, 31};
}

std::array<uint8_t, 3> UHumanAtlasCompositor::ResolveClothingColorRgb(
    const std::string &id, const std::array<uint8_t, 3> &fallback)
{
  if (id.empty() || id == "default") return fallback;
  if (id == "linen")    return {210, 198, 172};
  if (id == "cream")    return {226, 214, 184};
  if (id == "ochre")    return {186, 138, 58};
  if (id == "rust")     return {152, 74, 48};
  if (id == "crimson")  return {148, 44, 48};
  if (id == "forest")   return {58, 98, 62};
  if (id == "sage")     return {104, 134, 102};
  if (id == "navy")     return {48, 68, 104};
  if (id == "slate")    return {88, 98, 112};
  if (id == "indigo")   return {64, 58, 116};
  if (id == "plum")     return {106, 58, 92};
  if (id == "brown")    return {104, 72, 46};
  if (id == "tan")      return {166, 132, 92};
  if (id == "charcoal") return {62, 64, 68};
  if (id == "black")    return {36, 36, 40};
  if (id == "gold")     return {204, 168, 68};
  return fallback;
}

HumanAtlasCompositeResult
UHumanAtlasCompositor::Composite(const std::filesystem::path &layersRoot,
                                 const HumanAppearance &rawLook,
                                 const std::string &effectiveSkinId,
                                 UHumanAtlasLayerCache *layerCache)
{
  HumanAtlasCompositeResult result;
  auto look = rawLook;
  look.Normalize();

  UHumanAtlasLayerCache localCache;
  UHumanAtlasLayerCache &cache = layerCache ? *layerCache : localCache;

  const auto load = [&](const std::string &rel) -> const DecodedLayerRgba *
  {
    return cache.LoadLayer(layersRoot / rel);
  };

  const std::string &body = look.bodyVariant;
  const DecodedLayerRgba *skinBase = load("base/" + body + "_skin.png");
  if (!skinBase || skinBase->Width != kAtlasSize ||
      skinBase->Height != kAtlasSize)
  {
    return result;
  }

  result.Width = kAtlasSize;
  result.Height = kAtlasSize;
  result.Pixels.assign(static_cast<size_t>(kAtlasSize) *
                           static_cast<size_t>(kAtlasSize) * 4u,
                       0u);

  const auto skinRgb = ResolveSkinToneRgb(look.skinToneId);
  const auto eyeRgb = ResolveEyeColorRgb(look.eyeColorId);
  const auto hairRgb = ResolveHairColorRgb(look.hairColorId);
  const DefaultSkinOutfit defaults = DefaultsForSkin(effectiveSkinId);

  // 1. Base shaded skin
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize, skinBase, &skinRgb);

  // 2. Eyes (sclera untinted + tinted iris)
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("face/eyes_white.png"), nullptr);
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("face/eyes_iris.png"), &eyeRgb);

  // 3. Face style (eyebrows, mouth, freckles, scar, wrinkles)
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("face/style_" + look.faceStyleId + ".png"), nullptr);

  // 4. Facial hair (male only; Normalize already forces none on female)
  if (look.facialHairId != "none")
  {
    BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
              load("facial_hair/" + look.facialHairId + ".png"), &hairRgb);
  }

  // 5. Hair UV islands (all hairstyles read from this union island)
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("base/hair_all.png"), &hairRgb);

  // 6. Bottom layer (trousers / breeches / skirt / reinforced)
  const std::string bottomId =
      look.bottomId == "default" ? defaults.bottomId : look.bottomId;
  const auto bottomRgb =
      ResolveClothingColorRgb(look.bottomColor, defaults.bottomColor);
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("bottom/" + body + "_" + bottomId + ".png"), &bottomRgb);

  // 7. Footwear layer (shoes / boots / heavy_boots / sandals)
  const std::string footwearId =
      look.footwearId == "default" ? defaults.footwearId : look.footwearId;
  const auto footwearRgb =
      ResolveClothingColorRgb(look.footwearColor, defaults.footwearColor);
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("footwear/" + body + "_" + footwearId + ".png"), &footwearRgb);

  // 8. Top layer (primary + accent)
  const std::string topId =
      look.topId == "default" ? defaults.topId : look.topId;
  const auto topPrimaryRgb =
      ResolveClothingColorRgb(look.topPrimaryColor, defaults.topPrimary);
  const auto topAccentRgb =
      ResolveClothingColorRgb(look.topAccentColor, defaults.topAccent);
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("top/" + body + "_" + topId + "_primary.png"), &topPrimaryRgb);
  BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
            load("top/" + body + "_" + topId + "_accent.png"), &topAccentRgb);

  // 9. Outerwear overlay (belt / sash / cloak / leather_apron / bandolier / shoulder_cape)
  if (look.outerwearId != "none")
  {
    const auto outerwearRgb =
        ResolveClothingColorRgb(look.outerwearColor, defaults.outerwearColor);
    BlitLayer(result.Pixels, kAtlasSize, kAtlasSize,
              load("outerwear/" + body + "_" + look.outerwearId + ".png"),
              &outerwearRgb);
  }

  result.Valid = true;
  return result;
}

} // namespace cutum
