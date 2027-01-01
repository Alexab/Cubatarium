#pragma once

#include "Core/PortableHash.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>

namespace cutum
{

struct HumanAppearance
{
  // Core v1 fields (preserved for backward compatibility)
  std::string bodyVariant{"male"};
  std::string hairstyleId{"short"};
  std::string hairColorId{"chestnut"};

  // Extended v2 modular appearance fields
  float heightScale{1.0f};
  std::string skinToneId{"light"};
  std::string eyeColorId{"hazel"};
  std::string faceStyleId{"calm"};
  std::string facialHairId{"none"};

  // Independent recolorable clothing layers
  std::string topId{"default"};
  std::string topPrimaryColor{"default"};
  std::string topAccentColor{"default"};
  std::string bottomId{"default"};
  std::string bottomColor{"default"};
  std::string footwearId{"default"};
  std::string footwearColor{"default"};
  std::string outerwearId{"none"};
  std::string outerwearColor{"default"};

  // 3D cosmetic role accessories (auto-hidden when real armor occupies slot)
  std::string headwearAccessoryId{"none"};
  std::string backAccessoryId{"none"};

  static constexpr float kMinHeightScale = 0.95f;
  static constexpr float kMaxHeightScale = 1.04f;

  static constexpr std::array<const char *, 2> Bodies{"male", "female"};
  static constexpr std::array<const char *, 8> SkinTones{
      "light", "porcelain", "fair", "warm", "olive", "tan", "brown", "deep"};
  static constexpr std::array<const char *, 6> EyeColors{
      "hazel", "brown", "blue", "green", "gray", "amber"};
  static constexpr std::array<const char *, 6> FaceStyles{
      "calm", "smiling", "stern", "freckles", "scar", "aged"};
  static constexpr std::array<const char *, 12> Hairstyles{
      "none", "short", "bob", "long", "ponytail", "curly",
      "braid", "mohawk", "bun", "side_part", "shaggy", "buzz"};
  static constexpr std::array<const char *, 8> Colors{
      "black", "chestnut", "brown", "blond", "ginger",
      "auburn", "gray", "white"};
  static constexpr std::array<const char *, 5> LegacyColors{
      "black", "chestnut", "brown", "blond", "ginger"};
  static constexpr std::array<const char *, 5> FacialHairs{
      "none", "stubble", "mustache", "short_beard", "full_beard"};
  static constexpr std::array<const char *, 9> Tops{
      "default", "tunic", "shirt", "vest", "apron",
      "brigandine", "gambeson", "cloak_tunic", "robe"};
  static constexpr std::array<const char *, 5> Bottoms{
      "default", "trousers", "breeches", "skirt", "reinforced"};
  static constexpr std::array<const char *, 5> Footwears{
      "default", "shoes", "boots", "heavy_boots", "sandals"};
  static constexpr std::array<const char *, 7> Outerwears{
      "none", "belt", "sash", "cloak", "leather_apron", "bandolier",
      "shoulder_cape"};
  static constexpr std::array<const char *, 17> ClothingColors{
      "default", "linen", "cream", "ochre", "rust", "crimson",
      "forest", "sage", "navy", "slate", "indigo", "plum",
      "brown", "tan", "charcoal", "black", "gold"};
  static constexpr std::array<const char *, 7> HeadwearAccessories{
      "none", "straw_hat", "wool_cap", "hood", "bandana",
      "smith_goggles", "ranger_hat"};
  static constexpr std::array<const char *, 6> BackAccessories{
      "none", "quiver", "travel_pack", "shepherd_pack",
      "merchant_pack", "tool_pack"};

  template <size_t N>
  static bool IsValidOption(const std::array<const char *, N> &options,
                            const std::string &s)
  {
    for (const char *v : options)
    {
      if (s == v)
        return true;
    }
    return false;
  }

  void Normalize()
  {
    if (!IsValidOption(Bodies, bodyVariant))
      bodyVariant = "male";
    if (!std::isfinite(heightScale))
      heightScale = 1.0f;
    heightScale = std::clamp(heightScale, kMinHeightScale, kMaxHeightScale);
    if (!IsValidOption(SkinTones, skinToneId))
      skinToneId = "light";
    if (!IsValidOption(EyeColors, eyeColorId))
      eyeColorId = "hazel";
    if (!IsValidOption(FaceStyles, faceStyleId))
      faceStyleId = "calm";
    if (!IsValidOption(Hairstyles, hairstyleId))
      hairstyleId = "short";
    if (!IsValidOption(Colors, hairColorId))
      hairColorId = "chestnut";
    if (!IsValidOption(FacialHairs, facialHairId))
      facialHairId = "none";
    if (bodyVariant == "female")
      facialHairId = "none";
    if (!IsValidOption(Tops, topId))
      topId = "default";
    if (!IsValidOption(ClothingColors, topPrimaryColor))
      topPrimaryColor = "default";
    if (!IsValidOption(ClothingColors, topAccentColor))
      topAccentColor = "default";
    if (!IsValidOption(Bottoms, bottomId))
      bottomId = "default";
    if (!IsValidOption(ClothingColors, bottomColor))
      bottomColor = "default";
    if (!IsValidOption(Footwears, footwearId))
      footwearId = "default";
    if (!IsValidOption(ClothingColors, footwearColor))
      footwearColor = "default";
    if (!IsValidOption(Outerwears, outerwearId))
      outerwearId = "none";
    if (!IsValidOption(ClothingColors, outerwearColor))
      outerwearColor = "default";
    if (!IsValidOption(HeadwearAccessories, headwearAccessoryId))
      headwearAccessoryId = "none";
    if (!IsValidOption(BackAccessories, backAccessoryId))
      backAccessoryId = "none";
  }

  /// True when all texture-affecting v2 fields are at defaults and hair color
  /// matches one of the 5 pre-baked legacy atlases.
  bool IsLegacyPrebakedTexture() const
  {
    return IsValidOption(LegacyColors, hairColorId) &&
           skinToneId == "light" && eyeColorId == "hazel" &&
           faceStyleId == "calm" && facialHairId == "none" &&
           topId == "default" && topPrimaryColor == "default" &&
           topAccentColor == "default" && bottomId == "default" &&
           bottomColor == "default" && footwearId == "default" &&
           footwearColor == "default" && outerwearId == "none" &&
           outerwearColor == "default";
  }

  bool HasDefaultGeometryExtras() const
  {
    return std::abs(heightScale - 1.0f) < 1e-4f &&
           headwearAccessoryId == "none" && backAccessoryId == "none";
  }

  /// Canonical texture descriptor (excludes hairstyle geometry, 3D accessories,
  /// and heightScale so bots sharing skin/face/clothing share one GPU atlas).
  std::string TextureCompositeDescriptor(const std::string &effectiveSkinId = {}) const
  {
    return effectiveSkinId + "|" + bodyVariant + "|" + skinToneId + "|" +
           eyeColorId + "|" + faceStyleId + "|" + hairColorId + "|" +
           facialHairId + "|" + topId + ":" + topPrimaryColor + ":" +
           topAccentColor + "|" + bottomId + ":" + bottomColor + "|" +
           footwearId + ":" + footwearColor + "|" + outerwearId + ":" +
           outerwearColor;
  }

  /// Deterministic 64-bit portable hex digest for the composited 256x256 atlas.
  std::string TextureCompositeKey(const std::string &effectiveSkinId = {}) const
  {
    const std::string desc = TextureCompositeDescriptor(effectiveSkinId);
    const uint64_t hash = Fnv1a64(desc);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i)
    {
      out[static_cast<size_t>(i)] = kHex[(hash >> ((15 - i) * 4)) & 0xFu];
    }
    return out;
  }

  std::string Key() const
  {
    std::string base = bodyVariant + "/" + hairstyleId + "/" + hairColorId;
    if (IsLegacyPrebakedTexture() && HasDefaultGeometryExtras())
      return base;
    const int heightPct = static_cast<int>(std::lround(heightScale * 100.0f));
    return base + "/v2/" + skinToneId + "/" + eyeColorId + "/" + faceStyleId +
           "/" + facialHairId + "/" + topId + ":" + topPrimaryColor + ":" +
           topAccentColor + "/" + bottomId + ":" + bottomColor + "/" +
           footwearId + ":" + footwearColor + "/" + outerwearId + ":" +
           outerwearColor + "/" + headwearAccessoryId + "/" + backAccessoryId +
           "/" + std::to_string(heightPct);
  }
};

inline void to_json(nlohmann::json &j, const HumanAppearance &a)
{
  j = {{"body_variant", a.bodyVariant},
       {"hairstyle_id", a.hairstyleId},
       {"hair_color_id", a.hairColorId}};
  if (std::abs(a.heightScale - 1.0f) >= 1e-4f)
    j["height_scale"] = a.heightScale;
  if (a.skinToneId != "light")
    j["skin_tone_id"] = a.skinToneId;
  if (a.eyeColorId != "hazel")
    j["eye_color_id"] = a.eyeColorId;
  if (a.faceStyleId != "calm")
    j["face_style_id"] = a.faceStyleId;
  if (a.facialHairId != "none")
    j["facial_hair_id"] = a.facialHairId;
  if (a.topId != "default")
    j["top_id"] = a.topId;
  if (a.topPrimaryColor != "default")
    j["top_primary_color"] = a.topPrimaryColor;
  if (a.topAccentColor != "default")
    j["top_accent_color"] = a.topAccentColor;
  if (a.bottomId != "default")
    j["bottom_id"] = a.bottomId;
  if (a.bottomColor != "default")
    j["bottom_color"] = a.bottomColor;
  if (a.footwearId != "default")
    j["footwear_id"] = a.footwearId;
  if (a.footwearColor != "default")
    j["footwear_color"] = a.footwearColor;
  if (a.outerwearId != "none")
    j["outerwear_id"] = a.outerwearId;
  if (a.outerwearColor != "default")
    j["outerwear_color"] = a.outerwearColor;
  if (a.headwearAccessoryId != "none")
    j["headwear_accessory_id"] = a.headwearAccessoryId;
  if (a.backAccessoryId != "none")
    j["back_accessory_id"] = a.backAccessoryId;
}

inline void from_json(const nlohmann::json &j, HumanAppearance &a)
{
  a = HumanAppearance{};
  if (j.is_object())
  {
    auto readStr = [&](const char *k, std::string &v)
    {
      if (const auto it = j.find(k); it != j.end() && it->is_string())
        v = it->get<std::string>();
    };
    readStr("body_variant", a.bodyVariant);
    readStr("hairstyle_id", a.hairstyleId);
    readStr("hair_color_id", a.hairColorId);
    if (const auto it = j.find("height_scale"); it != j.end() && it->is_number())
      a.heightScale = it->get<float>();
    readStr("skin_tone_id", a.skinToneId);
    readStr("eye_color_id", a.eyeColorId);
    readStr("face_style_id", a.faceStyleId);
    readStr("facial_hair_id", a.facialHairId);
    readStr("top_id", a.topId);
    readStr("top_primary_color", a.topPrimaryColor);
    readStr("top_accent_color", a.topAccentColor);
    readStr("bottom_id", a.bottomId);
    readStr("bottom_color", a.bottomColor);
    readStr("footwear_id", a.footwearId);
    readStr("footwear_color", a.footwearColor);
    readStr("outerwear_id", a.outerwearId);
    readStr("outerwear_color", a.outerwearColor);
    readStr("headwear_accessory_id", a.headwearAccessoryId);
    readStr("back_accessory_id", a.backAccessoryId);
  }
  a.Normalize();
}

} // namespace cutum
