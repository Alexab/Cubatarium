#include "ResourcePacks/ResourcePackResolver.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace
{

using cutum::DefaultResourcePackSelection;
using cutum::ResourcePackSelection;
using cutum::ResourcePacksConfig;
using cutum::UResourcePackResolver;
using nlohmann::json;
namespace fs = std::filesystem;

int Failures = 0;

void Check(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

void WritePack(const fs::path &root, const std::string &dirName,
               const json &manifest)
{
  const fs::path packDir = root / "resource_packs" / dirName;
  fs::create_directories(packDir);
  std::ofstream out(packDir / "pack.json");
  out << manifest.dump(2);
}

void TestParseFromJsonAndLegacyMigration()
{
  // Empty JSON falls back to DefaultResourcePackSelection
  {
    const ResourcePacksConfig cfg =
        UResourcePackResolver::ParseFromJson(json::object());
    const auto def = DefaultResourcePackSelection();
    Check(cfg.DefaultPrimary == def.Primary,
          "empty config uses default primary pack");
    Check(cfg.DefaultEnabled == def.AllIds(),
          "empty config uses default enabled packs");
    Check(cfg.PlaceholderTileSize == 16 &&
              cfg.PlaceholderBackground == "#6b4a9e" &&
              cfg.PlaceholderCacheMaxEntries == 256,
          "placeholder defaults preserved");
  }

  // Legacy default_selection_version < 2 migrates old minetest+geology bundle
  {
    const json legacy = {
        {"resource_packs",
         {{"default_selection_version", 1},
          {"default_primary", {"minetest_default_16"}},
          {"default_secondary",
           {"cubatarium_geology_cc0", "cubatarium_worldgen_cc0"}},
          {"default_enabled",
           {"minetest_default_16", "cubatarium_geology_cc0",
            "cubatarium_worldgen_cc0"}}}}};
    const ResourcePacksConfig cfg =
        UResourcePackResolver::ParseFromJson(legacy);
    Check(cfg.DefaultPrimary == DefaultResourcePackSelection().Primary,
          "legacy v1 default selection migrates to cubatarium_worldgen_cc0");
  }

  // Explicit v2 user selection is NOT overwritten by migration
  {
    const json explicitV2 = {
        {"resource_packs",
         {{"default_selection_version", 2},
          {"default_primary", {"minetest_default_16"}},
          {"default_secondary", {"custom_overlay"}},
          {"placeholder",
           {{"tile_size", 32}, {"background", "#123456"}, {"max_entries", 512}}}}}};
    const ResourcePacksConfig cfg =
        UResourcePackResolver::ParseFromJson(explicitV2);
    Check(cfg.DefaultPrimary == std::vector<std::string>{"minetest_default_16"},
          "explicit v2 primary selection preserved");
    Check(cfg.DefaultSecondary == std::vector<std::string>{"custom_overlay"},
          "explicit v2 secondary selection preserved");
    Check(cfg.PlaceholderTileSize == 32 &&
              cfg.PlaceholderBackground == "#123456" &&
              cfg.PlaceholderCacheMaxEntries == 512,
          "custom placeholder settings parsed");
  }
}

void TestListInstalledAndResolveRules()
{
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path tempRoot =
      fs::temp_directory_path() / ("cuba_rp_resolver_" + std::to_string(stamp));
  const fs::path assetRoot = tempRoot / "asset";
  const fs::path writableRoot = tempRoot / "writable";
  fs::create_directories(assetRoot);
  fs::create_directories(writableRoot);

  WritePack(assetRoot, "base_pack",
            {{"id", "base_pack"},
             {"name", "Base Pack"},
             {"priority", 0},
             {"resolution", 16}});
  WritePack(assetRoot, "addon_pack",
            {{"id", "addon_pack"},
             {"name", "Addon Pack"},
             {"priority", 5},
             {"depends", {"base_pack"}}});
  WritePack(assetRoot, "conflict_pack",
            {{"id", "conflict_pack"},
             {"name", "Conflict Pack"},
             {"priority", 1},
             {"conflicts", {"base_pack"}}});
  // Staging dirs prefixed with '_' must be ignored by ListInstalled
  WritePack(assetRoot, "_build_staging_tmp",
            {{"id", "staging_pack"}, {"name", "Ignored Staging"}});
  // Writable root overrides asset root pack with same id
  WritePack(writableRoot, "base_pack",
            {{"id", "base_pack"},
             {"name", "Base Pack Override"},
             {"priority", 2},
             {"resolution", 32}});

  const auto installed =
      UResourcePackResolver::ListInstalled(assetRoot, writableRoot);
  Check(installed.size() == 3,
        "ListInstalled finds 3 packs and ignores _-prefixed dirs");
  bool sawWritableOverride = false;
  for (const auto &info : installed)
  {
    if (info.Id == "base_pack")
    {
      sawWritableOverride = info.FromWritableRoot &&
                            info.DisplayName == "Base Pack Override" &&
                            info.Resolution == 32;
    }
  }
  Check(sawWritableOverride,
        "writable root manifest overrides asset root manifest");

  UResourcePackResolver resolver;

  // Missing dependency refuses entire merge (returns empty)
  {
    ResourcePackSelection sel;
    sel.Primary = {"addon_pack"};
    const auto resolved = resolver.Resolve(sel, assetRoot, writableRoot);
    Check(resolved.empty(),
          "missing Depends pack refuses complete resource-pack merge");
  }

  // Conflict refuses entire merge (returns empty)
  {
    ResourcePackSelection sel;
    sel.Primary = {"base_pack", "conflict_pack"};
    const auto resolved = resolver.Resolve(sel, assetRoot, writableRoot);
    Check(resolved.empty(),
          "enabled Conflicts pack refuses complete resource-pack merge");
  }

  // Valid Primary + Secondary resolves with ascending EffectivePriority
  // (Primary tier 0 < Secondary tier 1)
  {
    ResourcePackSelection sel;
    sel.Primary = {"base_pack"};
    sel.Secondary = {"addon_pack"};
    const auto resolved = resolver.Resolve(sel, assetRoot, writableRoot);
    Check(resolved.size() == 2, "valid Primary+Secondary selection resolves");
    Check(resolved.size() == 2 && resolved[0].Id == "base_pack" &&
              resolved[1].Id == "addon_pack" &&
              resolved[0].EffectivePriority < resolved[1].EffectivePriority,
          "tier priority orders Primary before Secondary");
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
}

} // namespace

int main()
{
  TestParseFromJsonAndLegacyMigration();
  TestListInstalledAndResolveRules();

  if (Failures != 0)
  {
    std::cerr << "resource_pack_resolver_test: " << Failures << " failure(s)\n";
    return 1;
  }
  std::cout << "resource_pack_resolver_test: PASS\n";
  return 0;
}
