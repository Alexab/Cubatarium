#include "Creatures/Core/RoleAppearancePreset.h"
#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>

namespace cutum
{
namespace
{

uint64_t SplitMix64(uint64_t &state) noexcept
{
  uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

template <size_t N>
std::string PickFromArray(const std::array<const char *, N> &arr,
                          uint64_t &rng)
{
  return arr[static_cast<size_t>(SplitMix64(rng) % N)];
}

std::string PickFromList(const std::vector<std::string> &list,
                         const std::string &fallback, uint64_t &rng)
{
  if (list.empty())
    return fallback;
  return list[static_cast<size_t>(SplitMix64(rng) % list.size())];
}

void ReadStringArray(const nlohmann::json &j, const char *key,
                     std::vector<std::string> &out)
{
  const auto it = j.find(key);
  if (it == j.end() || !it->is_array())
    return;
  out.clear();
  for (const auto &v : *it)
  {
    if (v.is_string())
      out.push_back(v.get<std::string>());
  }
}

} // namespace

HumanAppearance RollAppearanceFromPreset(const RoleAppearancePreset &preset,
                                         uint64_t seed)
{
  uint64_t rng = Fnv1a64(preset.RoleId, seed ^ 0x517cc1b727220a95ULL);
  HumanAppearance a;

  const auto pickOrAll = [&](const std::vector<std::string> &opts,
                             const auto &allArr) -> std::string
  {
    if (!opts.empty())
      return opts[static_cast<size_t>(SplitMix64(rng) % opts.size())];
    return PickFromArray(allArr, rng);
  };

  a.bodyVariant = pickOrAll(preset.Bodies, HumanAppearance::Bodies);
  const float lo = std::clamp(preset.HeightMin, HumanAppearance::kMinHeightScale,
                              HumanAppearance::kMaxHeightScale);
  const float hi = std::clamp(preset.HeightMax, lo, HumanAppearance::kMaxHeightScale);
  const float u =
      static_cast<float>(SplitMix64(rng) & 0xFFFFu) / 65535.0f;
  a.heightScale = lo + (hi - lo) * u;

  a.skinToneId = pickOrAll(preset.SkinTones, HumanAppearance::SkinTones);
  a.eyeColorId = pickOrAll(preset.EyeColors, HumanAppearance::EyeColors);
  a.faceStyleId = pickOrAll(preset.FaceStyles, HumanAppearance::FaceStyles);
  a.hairstyleId = pickOrAll(preset.Hairstyles, HumanAppearance::Hairstyles);
  a.hairColorId = pickOrAll(preset.HairColors, HumanAppearance::Colors);
  a.facialHairId = pickOrAll(preset.FacialHairs, HumanAppearance::FacialHairs);
  a.topId = PickFromList(preset.Tops, "tunic", rng);
  a.topPrimaryColor = PickFromList(preset.TopPrimaryColors, "linen", rng);
  a.topAccentColor = PickFromList(preset.TopAccentColors, "brown", rng);
  a.bottomId = PickFromList(preset.Bottoms, "trousers", rng);
  a.bottomColor = PickFromList(preset.BottomColors, "brown", rng);
  a.footwearId = PickFromList(preset.Footwears, "boots", rng);
  a.footwearColor = PickFromList(preset.FootwearColors, "brown", rng);
  a.outerwearId = PickFromList(preset.Outerwears, "none", rng);
  a.outerwearColor = PickFromList(preset.OuterwearColors, "brown", rng);
  a.headwearAccessoryId =
      PickFromList(preset.HeadwearAccessories, "none", rng);
  a.backAccessoryId = PickFromList(preset.BackAccessories, "none", rng);
  a.Normalize();
  return a;
}

HumanAppearance RollRandomHumanAppearance(uint64_t seed)
{
  RoleAppearancePreset any;
  any.RoleId = "random";
  any.HeightMin = 0.96f;
  any.HeightMax = 1.03f;
  any.Tops = {"tunic", "shirt", "vest", "apron",
              "brigandine", "gambeson", "cloak_tunic", "robe"};
  any.TopPrimaryColors = {"linen", "cream", "ochre", "rust", "crimson",
                          "forest", "sage", "navy", "slate", "indigo",
                          "plum", "brown", "tan", "charcoal", "gold"};
  any.TopAccentColors = {"linen", "cream", "ochre", "rust", "brown",
                         "tan", "charcoal", "gold", "sage", "slate"};
  any.Bottoms = {"trousers", "breeches", "skirt", "reinforced"};
  any.BottomColors = {"brown", "tan", "charcoal", "slate", "navy",
                      "forest", "linen", "black"};
  any.Footwears = {"shoes", "boots", "heavy_boots", "sandals"};
  any.FootwearColors = {"brown", "tan", "charcoal", "black"};
  any.Outerwears = {"none", "none", "belt", "sash",
                    "cloak", "leather_apron", "bandolier", "shoulder_cape"};
  any.OuterwearColors = {"brown", "tan", "charcoal", "forest",
                         "navy", "crimson", "ochre"};
  any.HeadwearAccessories = {"none", "none", "none", "straw_hat", "wool_cap",
                             "hood", "bandana", "smith_goggles", "ranger_hat"};
  any.BackAccessories = {"none", "none", "none", "quiver", "travel_pack",
                         "shepherd_pack", "merchant_pack", "tool_pack"};
  return RollAppearanceFromPreset(any, seed);
}

const std::vector<std::string> &AllRoleAppearancePresetIds()
{
  static const std::vector<std::string> kIds = {
      "companion",       "villager",      "farmer",        "shepherd",
      "hunter",          "fisherman",     "trader",        "wandering_trader",
      "guard",           "bandit_raider", "bandit_archer", "bandit_leader",
      "woodcutter",      "miner",         "blacksmith",    "builder"};
  return kIds;
}

RoleAppearancePreset MakeBuiltinRoleAppearancePreset(const std::string &roleId)
{
  RoleAppearancePreset p;
  p.RoleId = roleId;
  p.DisplayName = roleId;
  p.Bodies = {"male", "female"};
  p.SkinTones = {"porcelain", "fair", "light", "warm",
                 "olive", "tan", "brown", "deep"};
  p.EyeColors = {"hazel", "brown", "blue", "green", "gray", "amber"};
  p.FaceStyles = {"calm", "smiling", "freckles"};
  p.Hairstyles = {"short", "bob", "long", "ponytail",
                  "curly", "braid", "bun", "side_part", "shaggy"};
  p.HairColors = {"black", "chestnut", "brown", "blond",
                  "ginger", "auburn", "gray"};
  p.FacialHairs = {"none", "none", "stubble", "short_beard"};

  if (roleId == "farmer")
  {
    p.DisplayName = "Farmer";
    p.Tops = {"shirt", "tunic", "apron"};
    p.TopPrimaryColors = {"linen", "cream", "ochre", "sage"};
    p.TopAccentColors = {"brown", "tan", "ochre"};
    p.Bottoms = {"trousers", "breeches"};
    p.BottomColors = {"brown", "tan", "slate"};
    p.Footwears = {"boots", "shoes"};
    p.FootwearColors = {"brown", "tan"};
    p.Outerwears = {"belt", "leather_apron", "sash"};
    p.OuterwearColors = {"brown", "tan", "ochre"};
    p.HeadwearAccessories = {"straw_hat", "straw_hat", "none"};
    p.BackAccessories = {"none", "tool_pack"};
  }
  else if (roleId == "shepherd")
  {
    p.DisplayName = "Shepherd";
    p.Tops = {"tunic", "vest", "cloak_tunic"};
    p.TopPrimaryColors = {"cream", "linen", "sage", "tan"};
    p.TopAccentColors = {"brown", "ochre", "forest"};
    p.Bottoms = {"breeches", "trousers"};
    p.BottomColors = {"brown", "tan", "charcoal"};
    p.Footwears = {"boots", "shoes"};
    p.FootwearColors = {"brown", "tan"};
    p.Outerwears = {"shoulder_cape", "cloak", "sash"};
    p.OuterwearColors = {"cream", "tan", "brown"};
    p.HeadwearAccessories = {"wool_cap", "straw_hat", "none"};
    p.BackAccessories = {"shepherd_pack", "shepherd_pack", "travel_pack"};
  }
  else if (roleId == "hunter")
  {
    p.DisplayName = "Hunter";
    p.FaceStyles = {"calm", "stern", "scar", "freckles"};
    p.Tops = {"vest", "cloak_tunic", "tunic"};
    p.TopPrimaryColors = {"forest", "sage", "brown", "tan"};
    p.TopAccentColors = {"brown", "tan", "charcoal"};
    p.Bottoms = {"breeches", "trousers", "reinforced"};
    p.BottomColors = {"brown", "charcoal", "forest"};
    p.Footwears = {"boots", "heavy_boots"};
    p.FootwearColors = {"brown", "black"};
    p.Outerwears = {"cloak", "bandolier", "shoulder_cape"};
    p.OuterwearColors = {"forest", "brown", "sage"};
    p.HeadwearAccessories = {"hood", "ranger_hat", "none"};
    p.BackAccessories = {"quiver", "quiver", "travel_pack"};
  }
  else if (roleId == "fisherman")
  {
    p.DisplayName = "Fisherman";
    p.FaceStyles = {"calm", "smiling", "aged", "freckles"};
    p.Tops = {"shirt", "vest", "tunic"};
    p.TopPrimaryColors = {"navy", "slate", "linen", "sage"};
    p.TopAccentColors = {"cream", "tan", "ochre"};
    p.Bottoms = {"breeches", "trousers"};
    p.BottomColors = {"navy", "slate", "brown"};
    p.Footwears = {"boots", "sandals"};
    p.FootwearColors = {"brown", "charcoal"};
    p.Outerwears = {"belt", "sash", "none"};
    p.OuterwearColors = {"tan", "navy", "brown"};
    p.HeadwearAccessories = {"straw_hat", "wool_cap", "none"};
    p.BackAccessories = {"none", "travel_pack"};
  }
  else if (roleId == "trader" || roleId == "wandering_trader")
  {
    p.DisplayName =
        roleId == "wandering_trader" ? "Wandering Trader" : "Trader";
    p.FaceStyles = {"smiling", "calm", "aged"};
    p.Tops = {"robe", "vest", "cloak_tunic"};
    p.TopPrimaryColors = {"indigo", "plum", "crimson", "navy", "gold"};
    p.TopAccentColors = {"gold", "cream", "ochre"};
    p.Bottoms = {"trousers", "breeches"};
    p.BottomColors = {"charcoal", "navy", "brown", "plum"};
    p.Footwears = {"boots", "shoes"};
    p.FootwearColors = {"brown", "black", "tan"};
    p.Outerwears = {"sash", "cloak", "shoulder_cape"};
    p.OuterwearColors = {"gold", "crimson", "indigo", "ochre"};
    p.HeadwearAccessories =
        roleId == "wandering_trader"
            ? std::vector<std::string>{"ranger_hat", "hood", "wool_cap"}
            : std::vector<std::string>{"wool_cap", "none"};
    p.BackAccessories =
        roleId == "wandering_trader"
            ? std::vector<std::string>{"merchant_pack"}
            : std::vector<std::string>{"merchant_pack", "none"};
  }
  else if (roleId == "guard")
  {
    p.DisplayName = "Guard";
    p.BaseSkinId = "human_guard";
    p.HeightMin = 0.99f;
    p.HeightMax = 1.04f;
    p.FaceStyles = {"stern", "calm", "scar"};
    p.Tops = {"brigandine", "gambeson"};
    p.TopPrimaryColors = {"navy", "slate", "crimson"};
    p.TopAccentColors = {"gold", "cream", "charcoal"};
    p.Bottoms = {"reinforced", "trousers"};
    p.BottomColors = {"slate", "charcoal", "navy"};
    p.Footwears = {"heavy_boots", "boots"};
    p.FootwearColors = {"black", "charcoal", "brown"};
    p.Outerwears = {"belt", "shoulder_cape", "bandolier"};
    p.OuterwearColors = {"charcoal", "navy", "brown"};
    p.HeadwearAccessories = {"none"};
    p.BackAccessories = {"none", "travel_pack"};
  }
  else if (roleId == "bandit_raider" || roleId == "bandit_archer" ||
           roleId == "bandit_leader")
  {
    p.DisplayName = roleId == "bandit_leader"
                        ? "Bandit Leader"
                        : (roleId == "bandit_archer" ? "Bandit Archer"
                                                     : "Bandit Raider");
    p.FaceStyles = {"stern", "scar", "calm"};
    p.Hairstyles = {"short", "mohawk", "shaggy", "buzz", "ponytail", "none"};
    p.FacialHairs = {"none", "stubble", "short_beard", "full_beard", "mustache"};
    p.Tops = roleId == "bandit_leader"
                 ? std::vector<std::string>{"brigandine", "cloak_tunic"}
                 : std::vector<std::string>{"vest", "gambeson", "brigandine"};
    p.TopPrimaryColors = {"charcoal", "black", "rust", "crimson", "brown"};
    p.TopAccentColors = {"crimson", "rust", "black", "charcoal"};
    p.Bottoms = {"reinforced", "trousers", "breeches"};
    p.BottomColors = {"black", "charcoal", "brown"};
    p.Footwears = {"heavy_boots", "boots"};
    p.FootwearColors = {"black", "charcoal"};
    p.Outerwears = roleId == "bandit_leader"
                       ? std::vector<std::string>{"cloak", "shoulder_cape"}
                       : std::vector<std::string>{"bandolier", "belt", "cloak"};
    p.OuterwearColors = {"black", "crimson", "charcoal", "rust"};
    p.HeadwearAccessories =
        roleId == "bandit_archer"
            ? std::vector<std::string>{"hood", "bandana"}
            : std::vector<std::string>{"bandana", "hood", "none"};
    p.BackAccessories =
        roleId == "bandit_archer"
            ? std::vector<std::string>{"quiver"}
            : std::vector<std::string>{"none", "travel_pack"};
  }
  else if (roleId == "woodcutter")
  {
    p.DisplayName = "Woodcutter";
    p.HeightMin = 0.99f;
    p.HeightMax = 1.04f;
    p.FacialHairs = {"stubble", "short_beard", "full_beard", "none"};
    p.Tops = {"shirt", "vest", "tunic"};
    p.TopPrimaryColors = {"rust", "crimson", "forest", "ochre"};
    p.TopAccentColors = {"brown", "tan", "charcoal"};
    p.Bottoms = {"trousers", "reinforced"};
    p.BottomColors = {"brown", "charcoal", "slate"};
    p.Footwears = {"heavy_boots", "boots"};
    p.FootwearColors = {"brown", "black"};
    p.Outerwears = {"belt", "bandolier", "none"};
    p.OuterwearColors = {"brown", "tan"};
    p.HeadwearAccessories = {"wool_cap", "none"};
    p.BackAccessories = {"tool_pack", "none"};
  }
  else if (roleId == "miner")
  {
    p.DisplayName = "Miner";
    p.FaceStyles = {"stern", "calm", "aged"};
    p.FacialHairs = {"stubble", "short_beard", "full_beard", "mustache", "none"};
    p.Tops = {"shirt", "vest", "gambeson"};
    p.TopPrimaryColors = {"slate", "charcoal", "brown", "ochre"};
    p.TopAccentColors = {"tan", "ochre", "charcoal"};
    p.Bottoms = {"reinforced", "trousers"};
    p.BottomColors = {"charcoal", "slate", "brown"};
    p.Footwears = {"heavy_boots", "boots"};
    p.FootwearColors = {"black", "charcoal"};
    p.Outerwears = {"belt", "bandolier", "leather_apron"};
    p.OuterwearColors = {"brown", "charcoal"};
    p.HeadwearAccessories = {"smith_goggles", "bandana", "wool_cap"};
    p.BackAccessories = {"tool_pack"};
  }
  else if (roleId == "blacksmith")
  {
    p.DisplayName = "Blacksmith";
    p.HeightMin = 0.99f;
    p.HeightMax = 1.04f;
    p.FaceStyles = {"stern", "calm", "aged", "scar"};
    p.FacialHairs = {"short_beard", "full_beard", "mustache", "stubble", "none"};
    p.Tops = {"apron", "shirt", "vest"};
    p.TopPrimaryColors = {"charcoal", "brown", "slate", "rust"};
    p.TopAccentColors = {"brown", "ochre", "tan"};
    p.Bottoms = {"reinforced", "trousers"};
    p.BottomColors = {"charcoal", "black", "brown"};
    p.Footwears = {"heavy_boots", "boots"};
    p.FootwearColors = {"black", "brown"};
    p.Outerwears = {"leather_apron", "belt"};
    p.OuterwearColors = {"brown", "charcoal", "tan"};
    p.HeadwearAccessories = {"smith_goggles", "bandana", "none"};
    p.BackAccessories = {"none", "tool_pack"};
  }
  else if (roleId == "builder")
  {
    p.DisplayName = "Builder";
    p.Tops = {"vest", "shirt", "apron"};
    p.TopPrimaryColors = {"ochre", "tan", "linen", "slate"};
    p.TopAccentColors = {"brown", "ochre", "charcoal"};
    p.Bottoms = {"trousers", "reinforced"};
    p.BottomColors = {"brown", "slate", "tan"};
    p.Footwears = {"boots", "heavy_boots"};
    p.FootwearColors = {"brown", "tan"};
    p.Outerwears = {"belt", "leather_apron"};
    p.OuterwearColors = {"brown", "tan"};
    p.HeadwearAccessories = {"bandana", "wool_cap", "none"};
    p.BackAccessories = {"tool_pack"};
  }
  else if (roleId == "companion")
  {
    p.DisplayName = "Companion";
    p.BaseSkinId = "human_adventurer";
    p.Tops = {"tunic", "vest", "cloak_tunic"};
    p.TopPrimaryColors = {"forest", "navy", "ochre", "rust", "sage"};
    p.TopAccentColors = {"tan", "cream", "gold", "brown"};
    p.Bottoms = {"trousers", "breeches"};
    p.BottomColors = {"brown", "slate", "charcoal"};
    p.Footwears = {"boots"};
    p.FootwearColors = {"brown", "black"};
    p.Outerwears = {"belt", "shoulder_cape", "bandolier"};
    p.OuterwearColors = {"brown", "tan", "forest"};
    p.HeadwearAccessories = {"none", "ranger_hat", "hood"};
    p.BackAccessories = {"travel_pack", "quiver", "none"};
  }
  else
  {
    // villager default
    p.RoleId = roleId.empty() ? "villager" : roleId;
    p.DisplayName = "Villager";
    p.Tops = {"tunic", "shirt", "vest"};
    p.TopPrimaryColors = {"linen", "cream", "sage", "ochre",
                          "slate", "navy", "rust", "plum"};
    p.TopAccentColors = {"brown", "tan", "cream", "ochre"};
    p.Bottoms = {"trousers", "breeches", "skirt"};
    p.BottomColors = {"brown", "tan", "slate", "navy", "charcoal"};
    p.Footwears = {"shoes", "boots", "sandals"};
    p.FootwearColors = {"brown", "tan", "charcoal"};
    p.Outerwears = {"none", "belt", "sash"};
    p.OuterwearColors = {"brown", "tan", "ochre", "sage"};
    p.HeadwearAccessories = {"none", "none", "wool_cap", "straw_hat"};
    p.BackAccessories = {"none"};
  }
  return p;
}

bool URoleAppearancePresetStorage::LoadFromDirectory(
    const std::filesystem::path &directory)
{
  Presets.clear();
  if (!std::filesystem::is_directory(directory))
    return false;
  bool loadedAny = false;
  for (const auto &entry : std::filesystem::directory_iterator(directory))
  {
    if (!entry.is_regular_file() || entry.path().extension() != ".json")
      continue;
    std::ifstream in(entry.path());
    if (!in)
      continue;
    try
    {
      const nlohmann::json j = nlohmann::json::parse(in);
      if (!j.is_object())
        continue;
      const std::string roleId =
          j.value("role_id", entry.path().stem().string());
      if (roleId.empty())
        continue;
      RoleAppearancePreset p = MakeBuiltinRoleAppearancePreset(roleId);
      p.RoleId = roleId;
      p.DisplayName = j.value("display_name", p.DisplayName);
      p.BaseSkinId = j.value("base_skin_id", p.BaseSkinId);
      if (j.contains("height_min") && j["height_min"].is_number())
        p.HeightMin = j["height_min"].get<float>();
      if (j.contains("height_max") && j["height_max"].is_number())
        p.HeightMax = j["height_max"].get<float>();
      ReadStringArray(j, "bodies", p.Bodies);
      ReadStringArray(j, "skin_tones", p.SkinTones);
      ReadStringArray(j, "eye_colors", p.EyeColors);
      ReadStringArray(j, "face_styles", p.FaceStyles);
      ReadStringArray(j, "hairstyles", p.Hairstyles);
      ReadStringArray(j, "hair_colors", p.HairColors);
      ReadStringArray(j, "facial_hairs", p.FacialHairs);
      ReadStringArray(j, "tops", p.Tops);
      ReadStringArray(j, "top_primary_colors", p.TopPrimaryColors);
      ReadStringArray(j, "top_accent_colors", p.TopAccentColors);
      ReadStringArray(j, "bottoms", p.Bottoms);
      ReadStringArray(j, "bottom_colors", p.BottomColors);
      ReadStringArray(j, "footwears", p.Footwears);
      ReadStringArray(j, "footwear_colors", p.FootwearColors);
      ReadStringArray(j, "outerwears", p.Outerwears);
      ReadStringArray(j, "outerwear_colors", p.OuterwearColors);
      ReadStringArray(j, "headwear_accessories", p.HeadwearAccessories);
      ReadStringArray(j, "back_accessories", p.BackAccessories);
      Presets[roleId] = std::move(p);
      loadedAny = true;
    }
    catch (...)
    {
    }
  }
  return loadedAny;
}

const RoleAppearancePreset *
URoleAppearancePresetStorage::Find(const std::string &roleId) const
{
  const auto it = Presets.find(roleId);
  return it == Presets.end() ? nullptr : &it->second;
}

HumanAppearance
URoleAppearancePresetStorage::RollForRole(const std::string &roleId,
                                          uint64_t seed) const
{
  if (const auto *preset = Find(roleId))
    return RollAppearanceFromPreset(*preset, seed);
  return RollAppearanceFromPreset(MakeBuiltinRoleAppearancePreset(roleId),
                                  seed);
}

std::vector<std::string> URoleAppearancePresetStorage::SortedIds() const
{
  std::vector<std::string> out;
  out.reserve(Presets.size());
  for (const auto &[id, _] : Presets)
    out.push_back(id);
  std::sort(out.begin(), out.end());
  return out;
}

} // namespace cutum
