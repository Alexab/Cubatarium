#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Content/ContentTypeRegistry.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Objects/ObjectLibrary.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{

using cutum::ContentKind;
using cutum::UBlockDefinitionStorage;
using cutum::UBlockRegistry;
using cutum::UContentTypeRegistry;
using cutum::UCreatureDefinitionStorage;
using cutum::UItemDefinitionStorage;
using cutum::UObjectLibrary;
using cutum::USkinDefinitionStorage;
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

bool Contains(const std::vector<std::string> &vec, const std::string &needle)
{
  return std::find(vec.begin(), vec.end(), needle) != vec.end();
}

void TestMissingTypesFileFallsBackToMisc()
{
  UContentTypeRegistry reg;
  reg.LoadTypes("__nonexistent_types_file__.json");

  for (ContentKind kind : {ContentKind::Block, ContentKind::Object,
                           ContentKind::UCreature, ContentKind::Item})
  {
    const auto ids = reg.GetTypeIds(kind);
    Check(Contains(ids, "misc"),
          "missing types.json still seeds default misc category");
  }
  Check(reg.GetTypeDisplayName("misc") == "Misc",
        "default misc display name is Misc");
}

void TestSyntheticTypesJsonAndRealContentIndexing()
{
  const fs::path srcRoot(CUBATARIUM_SOURCE_DIR);
  const fs::path typesJson = srcRoot / "content" / "types.json";
  Check(fs::exists(typesJson), "repository content/types.json exists");

  UContentTypeRegistry reg;
  reg.LoadTypes(typesJson.string());

  // Seed block definitions (including emissive block for lighting category)
  auto blocks = std::make_shared<UBlockDefinitionStorage>();
  {
    std::unordered_map<cutum::BlockId, cutum::BlockDefinition> byId;
    std::unordered_map<std::string, cutum::BlockId> nameToId;
    auto addBlock = [&](cutum::BlockId id, const char *name,
                        const std::vector<std::string> &tags,
                        int emission = 0) {
      cutum::BlockDefinition def{};
      def.Id = id;
      def.Name = name;
      def.DisplayName = name;
      def.Physics = cutum::BlockPhysicsProfile::Solid();
      def.Types = tags;
      def.Lighting.Emission = emission;
      byId[id] = def;
      nameToId[name] = id;
    };
    addBlock(1, "stone", {"natural"});
    addBlock(2, "sand", {"natural"});
    addBlock(3, "dirt", {"natural"});
    addBlock(4, "grass", {"natural"});
    addBlock(5, "oak_planks", {"building"});
    addBlock(6, "oak_log", {"natural"});
    addBlock(7, "oak_leaves", {"natural"});
    addBlock(8, "water", {"natural"});
    addBlock(9, "cobblestone", {"building"});
    addBlock(10, "torch", {"decoration"}, 14);
    blocks->ReplaceAll(std::move(byId), std::move(nameToId));
  }
  reg.IndexBlocks(*blocks);
  const auto blockTypes = reg.GetTypeIds(ContentKind::Block);
  Check(!blockTypes.empty(), "block types populated after IndexBlocks");
  size_t totalBlockEntries = 0;
  for (const std::string &typeId : blockTypes)
  {
    const auto entries = reg.GetEntries(ContentKind::Block, typeId);
    const auto &view = reg.GetEntriesView(ContentKind::Block, typeId);
    Check(entries.size() == view.size(),
          "GetEntries and GetEntriesView agree for blocks");
    totalBlockEntries += entries.size();
  }
  Check(totalBlockEntries >= 10, "indexed blocks produce catalog entries");
  Check(!reg.GetEntriesView(ContentKind::Block, "lighting").empty(),
        "emissive block is auto-indexed into lighting category");

  // Index real prefabs / objects using registry backed by block definitions
  if (fs::exists(srcRoot / "objects"))
  {
    UBlockRegistry registry(nullptr, blocks);
    UObjectLibrary objects;
    objects.Load((srcRoot / "objects").string(), registry);
    reg.IndexObjects(objects);
    const auto objectTypes = reg.GetTypeIds(ContentKind::Object);
    size_t totalObjectEntries = 0;
    for (const std::string &typeId : objectTypes)
    {
      totalObjectEntries +=
          reg.GetEntriesView(ContentKind::Object, typeId).size();
    }
    Check(totalObjectEntries > 0, "real object library produces indexed entries");
  }

  // Index real creatures
  if (fs::exists(srcRoot / "models" / "creatures"))
  {
    UCreatureDefinitionStorage creatures;
    creatures.Load((srcRoot / "models" / "creatures").string());
    reg.IndexCreatures(creatures);
    const auto creatureTypes = reg.GetTypeIds(ContentKind::UCreature);
    size_t totalCreatures = 0;
    for (const std::string &typeId : creatureTypes)
    {
      totalCreatures +=
          reg.GetEntriesView(ContentKind::UCreature, typeId).size();
    }
    Check(totalCreatures > 0, "real creature catalog produces indexed entries");
  }

  // Index real items
  if (fs::exists(srcRoot / "models" / "items"))
  {
    UItemDefinitionStorage items;
    items.Load((srcRoot / "models" / "items").string());
    reg.IndexItems(items);
    const auto itemTypes = reg.GetTypeIds(ContentKind::Item);
    size_t totalItems = 0;
    for (const std::string &typeId : itemTypes)
    {
      totalItems += reg.GetEntriesView(ContentKind::Item, typeId).size();
    }
    Check(totalItems > 0, "real item catalog produces indexed entries");
  }

  // Index skins (if present)
  USkinDefinitionStorage skins;
  if (fs::exists(srcRoot / "models" / "skins"))
  {
    skins.Load((srcRoot / "models" / "skins").string());
  }
  reg.IndexSkins(skins);
  Check(reg.GetEntriesView(ContentKind::Block, "__unknown_type__").empty(),
        "unknown type falls back to empty misc entries view");
}

void TestCustomSortOrderAndDisplayNames()
{
  const fs::path tmpFile =
      fs::temp_directory_path() / "cubatarium_content_types_test.json";
  {
    std::ofstream out(tmpFile);
    out << R"({
      "blockTypes": [
        {"id": "stone", "displayName": "Stone Blocks", "sortOrder": 20},
        {"id": "wood", "displayName": "Wood Blocks", "sortOrder": 10}
      ],
      "itemTypes": [
        {"id": "tools", "displayName": "Tools", "sortOrder": 5}
      ]
    })";
  }

  UContentTypeRegistry reg;
  reg.LoadTypes(tmpFile.string());

  UBlockDefinitionStorage blocks;
  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> byId;
  std::unordered_map<std::string, cutum::BlockId> nameToId;
  cutum::BlockDefinition b1{};
  b1.Id = 1;
  b1.Name = "granite";
  b1.Types = {"stone"};
  byId[1] = b1;
  nameToId["granite"] = 1;
  cutum::BlockDefinition b2{};
  b2.Id = 2;
  b2.Name = "oak";
  b2.Types = {"wood"};
  byId[2] = b2;
  nameToId["oak"] = 2;
  blocks.ReplaceAll(std::move(byId), std::move(nameToId));
  reg.IndexBlocks(blocks);

  const auto blockIds = reg.GetTypeIds(ContentKind::Block);
  Check(blockIds.size() == 2 && blockIds[0] == "wood" &&
            blockIds[1] == "stone",
        "types sorted ascending by sortOrder");
  Check(reg.GetTypeDisplayName("wood") == "Wood Blocks" &&
            reg.GetTypeDisplayName("stone") == "Stone Blocks" &&
            reg.GetTypeDisplayName("tools") == "Tools",
        "custom display names preserved");

  std::error_code ec;
  fs::remove(tmpFile, ec);
}

} // namespace

int main()
{
  TestMissingTypesFileFallsBackToMisc();
  TestSyntheticTypesJsonAndRealContentIndexing();
  TestCustomSortOrderAndDisplayNames();

  if (Failures != 0)
  {
    std::cerr << "content_type_registry_test: " << Failures << " failure(s)\n";
    return 1;
  }
  std::cout << "content_type_registry_test: PASS\n";
  return 0;
}
