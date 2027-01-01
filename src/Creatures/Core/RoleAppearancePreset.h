#pragma once

#include "Creatures/Core/HumanAppearance.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct RoleAppearancePreset
{
  std::string RoleId;
  std::string DisplayName;
  std::string BaseSkinId;
  float HeightMin{0.96f};
  float HeightMax{1.03f};
  std::vector<std::string> Bodies;
  std::vector<std::string> SkinTones;
  std::vector<std::string> EyeColors;
  std::vector<std::string> FaceStyles;
  std::vector<std::string> Hairstyles;
  std::vector<std::string> HairColors;
  std::vector<std::string> FacialHairs;
  std::vector<std::string> Tops;
  std::vector<std::string> TopPrimaryColors;
  std::vector<std::string> TopAccentColors;
  std::vector<std::string> Bottoms;
  std::vector<std::string> BottomColors;
  std::vector<std::string> Footwears;
  std::vector<std::string> FootwearColors;
  std::vector<std::string> Outerwears;
  std::vector<std::string> OuterwearColors;
  std::vector<std::string> HeadwearAccessories;
  std::vector<std::string> BackAccessories;
};

/// Deterministically rolls a modular HumanAppearance from a role preset and
/// 64-bit seed using a platform-independent splitmix64 PRNG.
HumanAppearance RollAppearanceFromPreset(const RoleAppearancePreset &preset,
                                         uint64_t seed);

/// Deterministically rolls a random HumanAppearance across all valid options.
HumanAppearance RollRandomHumanAppearance(uint64_t seed);

/// Built-in fallback preset when disk preset JSONs are unavailable.
RoleAppearancePreset MakeBuiltinRoleAppearancePreset(const std::string &roleId);

/// Canonical list of all supported role preset IDs.
const std::vector<std::string> &AllRoleAppearancePresetIds();

/// Value-owned storage for `models/skins/role_presets/*.json` (no global
/// singleton; owned by caller / world / UI).
class URoleAppearancePresetStorage
{
public:
  bool LoadFromDirectory(const std::filesystem::path &directory);
  const RoleAppearancePreset *Find(const std::string &roleId) const;
  HumanAppearance RollForRole(const std::string &roleId, uint64_t seed) const;
  size_t Count() const { return Presets.size(); }
  std::vector<std::string> SortedIds() const;
  void Clear() { Presets.clear(); }

private:
  std::unordered_map<std::string, RoleAppearancePreset> Presets;
};

} // namespace cutum
