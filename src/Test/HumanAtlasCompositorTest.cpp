#include "Creatures/Core/HumanAppearance.h"
#include "Creatures/Core/RoleAppearancePreset.h"
#include "Creatures/Visual/HumanAtlasCompositor.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <set>
#include <string>

namespace
{

void Expect(bool cond, const char *msg, int &failures)
{
  if (!cond)
  {
    std::cerr << "human_atlas_compositor_test: FAILED: " << msg << '\n';
    ++failures;
  }
}

uint64_t HashPixels(const std::vector<uint8_t> &pixels)
{
  return cutum::Fnv1a64(
      std::string_view(reinterpret_cast<const char *>(pixels.data()),
                       pixels.size()));
}

} // namespace

int main()
{
  using namespace cutum;
  int failures = 0;

  // 1. HumanAppearance v2 normalization, legacy compatibility & serialization.
  {
    HumanAppearance def;
    Expect(def.IsLegacyPrebakedTexture(), "default is legacy prebaked", failures);
    Expect(def.Key() == "male/short/chestnut", "default key matches v1", failures);

    HumanAppearance custom;
    custom.bodyVariant = "female";
    custom.heightScale = 2.5f;
    custom.skinToneId = "tan";
    custom.eyeColorId = "blue";
    custom.faceStyleId = "freckles";
    custom.hairstyleId = "braid";
    custom.hairColorId = "auburn";
    custom.facialHairId = "full_beard"; // must normalize to none for female
    custom.topId = "apron";
    custom.topPrimaryColor = "forest";
    custom.topAccentColor = "gold";
    custom.bottomId = "skirt";
    custom.bottomColor = "navy";
    custom.footwearId = "sandals";
    custom.footwearColor = "brown";
    custom.outerwearId = "cloak";
    custom.outerwearColor = "crimson";
    custom.headwearAccessoryId = "straw_hat";
    custom.backAccessoryId = "quiver";
    custom.Normalize();

    Expect(std::abs(custom.heightScale - HumanAppearance::kMaxHeightScale) < 1e-5f,
           "heightScale clamped to max", failures);
    Expect(custom.facialHairId == "none",
           "female facialHairId normalized to none", failures);
    Expect(!custom.IsLegacyPrebakedTexture(),
           "customized v2 look requires modular composition", failures);

    nlohmann::json j = custom;
    const auto roundTripped = j.get<HumanAppearance>();
    Expect(roundTripped.Key() == custom.Key(),
           "v2 HumanAppearance JSON round trip", failures);

    // TextureCompositeKey ignores hairstyle, heightScale, and 3D accessories
    // so bots sharing skin/face/clothing share one cached GPU atlas.
    HumanAppearance sameTex = custom;
    sameTex.hairstyleId = "bun";
    sameTex.heightScale = 0.96f;
    sameTex.headwearAccessoryId = "hood";
    sameTex.backAccessoryId = "travel_pack";
    Expect(sameTex.TextureCompositeKey() == custom.TextureCompositeKey(),
           "composite texture key ignores hairstyle/height/accessories", failures);

    HumanAppearance diffTex = custom;
    diffTex.topPrimaryColor = "crimson";
    Expect(diffTex.TextureCompositeKey() != custom.TextureCompositeKey(),
           "changing clothing color changes composite texture key", failures);

    // Path traversal / malformed values normalize cleanly.
    HumanAppearance malicious;
    malicious.skinToneId = "../../etc/passwd";
    malicious.topId = "bad_top";
    malicious.headwearAccessoryId = "../hack";
    malicious.heightScale = -5.f;
    malicious.Normalize();
    Expect(malicious.skinToneId == "light" && malicious.topId == "default" &&
               malicious.headwearAccessoryId == "none" &&
               std::abs(malicious.heightScale - HumanAppearance::kMinHeightScale) < 1e-5f,
           "invalid modular fields normalize safely", failures);
  }

  // 2. Role appearance presets from disk + deterministic rolls.
  const std::filesystem::path srcRoot(CUBATARIUM_SOURCE_DIR);
  const std::filesystem::path presetsDir = srcRoot / "models/skins/role_presets";
  {
    URoleAppearancePresetStorage presets;
    Expect(presets.LoadFromDirectory(presetsDir),
           "load models/skins/role_presets", failures);
    Expect(presets.Count() >= 16, "at least 16 role presets loaded", failures);

    for (const auto &roleId : AllRoleAppearancePresetIds())
    {
      Expect(presets.Find(roleId) != nullptr, "all canonical role presets present",
             failures);
      const HumanAppearance a = presets.RollForRole(roleId, 123456789ULL);
      const HumanAppearance b = presets.RollForRole(roleId, 123456789ULL);
      Expect(a.Key() == b.Key(), "role preset roll is deterministic", failures);
      if (a.bodyVariant == "female")
        Expect(a.facialHairId == "none", "female preset never gets beard", failures);
    }

    std::set<std::string> farmerKeys;
    for (uint64_t seed = 1; seed <= 20; ++seed)
      farmerKeys.insert(presets.RollForRole("farmer", seed).Key());
    Expect(farmerKeys.size() >= 10,
           "distinct seeds yield diverse villager/farmer appearances", failures);
  }

  // 3. CPU 256x256 modular atlas compositor against real models/creatures/human/layers.
  const std::filesystem::path layersRoot = srcRoot / "models/creatures/human/layers";
  {
    Expect(UHumanAtlasCompositor::HasModularLayers(layersRoot),
           "modular layers directory present", failures);
    UHumanAtlasLayerCache cache;

    HumanAppearance lookA;
    lookA.bodyVariant = "male";
    lookA.skinToneId = "porcelain";
    lookA.eyeColorId = "blue";
    lookA.faceStyleId = "calm";
    lookA.hairColorId = "blond";
    lookA.facialHairId = "full_beard";
    lookA.topId = "tunic";
    lookA.topPrimaryColor = "forest";
    lookA.topAccentColor = "gold";
    lookA.bottomId = "trousers";
    lookA.bottomColor = "brown";
    lookA.footwearId = "boots";
    lookA.footwearColor = "black";
    lookA.outerwearId = "belt";
    lookA.outerwearColor = "brown";

    const auto atlasA =
        UHumanAtlasCompositor::Composite(layersRoot, lookA, "", &cache);
    Expect(atlasA.Valid && atlasA.Width == 256 && atlasA.Height == 256 &&
               atlasA.Pixels.size() == 256u * 256u * 4u,
           "composited male atlas has valid 256x256 RGBA payload", failures);
    Expect(cache.Count() >= 8, "decoded layer cache populated", failures);

    // Deterministic repeat produces byte-identical pixels.
    const auto atlasA2 =
        UHumanAtlasCompositor::Composite(layersRoot, lookA, "", &cache);
    Expect(atlasA2.Valid && atlasA2.Pixels == atlasA.Pixels,
           "compositor output is byte-identical on cache hit", failures);

    // Changing skin tone produces different pixels.
    HumanAppearance lookDarkSkin = lookA;
    lookDarkSkin.skinToneId = "deep";
    const auto atlasDark =
        UHumanAtlasCompositor::Composite(layersRoot, lookDarkSkin, "", &cache);
    Expect(atlasDark.Valid && HashPixels(atlasDark.Pixels) != HashPixels(atlasA.Pixels),
           "different skin tones produce distinct composited pixels", failures);

    // Changing clothing top & color produces different pixels.
    HumanAppearance lookBlacksmith = lookA;
    lookBlacksmith.topId = "apron";
    lookBlacksmith.topPrimaryColor = "charcoal";
    lookBlacksmith.outerwearId = "leather_apron";
    const auto atlasSmith =
        UHumanAtlasCompositor::Composite(layersRoot, lookBlacksmith, "", &cache);
    Expect(atlasSmith.Valid &&
               HashPixels(atlasSmith.Pixels) != HashPixels(atlasA.Pixels),
           "different clothing layers produce distinct composited pixels",
           failures);

    // Female body composites cleanly as well.
    HumanAppearance lookFemale = lookA;
    lookFemale.bodyVariant = "female";
    lookFemale.bottomId = "skirt";
    lookFemale.topId = "robe";
    lookFemale.topPrimaryColor = "plum";
    const auto atlasFemale =
        UHumanAtlasCompositor::Composite(layersRoot, lookFemale, "", &cache);
    Expect(atlasFemale.Valid &&
               HashPixels(atlasFemale.Pixels) != HashPixels(atlasA.Pixels),
           "female modular atlas composites cleanly", failures);
  }

  // 4. Verify all 11 3D cosmetic accessories exist on disk.
  {
    const std::filesystem::path accRoot =
        srcRoot / "models/creatures/human/accessories";
    for (const char *id : HumanAppearance::HeadwearAccessories)
    {
      if (std::string(id) == "none")
        continue;
      Expect(std::filesystem::is_regular_file(accRoot / id / "model.gltf") &&
                 std::filesystem::is_regular_file(accRoot / id / "wear.json") &&
                 std::filesystem::is_regular_file(accRoot / id / "textures/diffuse.png"),
             "headwear 3D accessory files present", failures);
    }
    for (const char *id : HumanAppearance::BackAccessories)
    {
      if (std::string(id) == "none")
        continue;
      Expect(std::filesystem::is_regular_file(accRoot / id / "model.gltf") &&
                 std::filesystem::is_regular_file(accRoot / id / "wear.json") &&
                 std::filesystem::is_regular_file(accRoot / id / "textures/diffuse.png"),
             "back 3D accessory files present", failures);
    }
  }

  if (failures != 0)
    return 1;
  std::cout << "human_atlas_compositor_test: OK\n";
  return 0;
}
