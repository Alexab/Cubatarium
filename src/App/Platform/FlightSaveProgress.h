#pragma once

#include "Core/Progress/IUProgressSink.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace cutum
{
// Only cooperative saves in marked copies. A second process observes the
// restored camera, inventory and block before any new movement input.
class FlightSaveProgress
{
  using Json = nlohmann::json;
  std::filesystem::path folder;
  std::filesystem::path output;
  std::string mode;
  Json info;
  glm::vec3 origin{};

  static Json Inventory(UWorld &world)
  {
    auto *items = world.GetPlayerInventory(world.GetCurrentUser());
    if (!items)
      throw std::runtime_error("missing progress inventory");
    auto data = Json::object();
    items->SerializeToJson(data);
    return data;
  }

  void Write(const char *file, const Json &row)
  {
    if (std::filesystem::exists(output / file))
      throw std::runtime_error("progress sample already exists");
    std::ofstream out(output / file);
    out << row.dump(2) << '\n';
    out.close();
    if (!out)
      throw std::runtime_error("progress sample write failed");
  }

public:
  FlightSaveProgress(std::filesystem::path destination, std::filesystem::path fixture)
      : folder(std::move(fixture)), output(std::move(destination))
  {
    std::ifstream input(folder / "flight-save-fixture.json");
    const auto marker = Json::parse(input);
    const auto name = folder.filename().string();
    mode = marker.at("mode").get<std::string>();
    if (name.rfind("EngineSmoke_", 0) != 0 || marker.at("world") != name ||
        marker.at("schema") != "flight-save-fixture.v1" ||
        !std::filesystem::equivalent(output, marker.at("output").get<std::string>()) ||
        (mode != "write" && mode != "read"))
      throw std::runtime_error("not an isolated save fixture");
  }

  void Entered(UWorld &world)
  {
    if (!std::filesystem::equivalent(folder, world.GetWorldFolderPath()))
      throw std::runtime_error("unexpected save directory");
    const auto camera = world.GetCurrentUserCamera();
    if (!camera)
      throw std::runtime_error("missing progress camera");
    origin = camera->GetPosition();
    info = {{"eye", {origin.x,origin.y,origin.z}}, {"inventory",Inventory(world)}};
    if (mode == "read")
    {
      std::ifstream input(output / "saved.json");
      const auto expected = Json::parse(input);
      const auto &cell = expected.at("cell");
      const glm::ivec3 pos(cell[0].get<int>(),cell[1].get<int>(),cell[2].get<int>());
      const auto &blocks = world.GetBlockWorld();
      info["resident"] = blocks.GetChunkManager().HasChunk(UChunkManager::WorldToChunk(pos));
      info["cell"] = cell;
      info["block"] = blocks.GetBlock(pos);
      Write("reopened.json",info);
    }
    else
      Write("entered.json",info);
  }

  void Save(UWorld &world)
  {
    if (mode != "write")
      return;
    if (!std::filesystem::equivalent(folder, world.GetWorldFolderPath()))
      throw std::runtime_error("progress save moved outside fixture");
    const auto eye = world.GetCurrentUserCamera()->GetPosition();
    const auto &blocks = world.GetBlockWorld();
    const auto stone = world.GetBlockRegistry().GetIdByTypeName("stone");
    const auto sand = world.GetBlockRegistry().GetIdByTypeName("sand");
    if (stone == BLOCK_AIR || sand == BLOCK_AIR || stone == sand)
      throw std::runtime_error("expected stone and sand in progress fixture");
    // Select a loaded nearby terrain cell, clear of the standing capsule.
    const auto center = glm::ivec3(glm::floor(eye + glm::vec3(0.5f)));
    glm::ivec3 pos{};
    bool found = false;
    for (int dy = 2; dy <= 4 && !found; ++dy)
      for (int dx : {2, -2, 3, -3})
      {
        const auto candidate = center + glm::ivec3(dx,-dy,0);
        if (glm::length(glm::vec3(candidate) - eye) <= 5.5f &&
            blocks.GetChunkManager().HasChunk(UChunkManager::WorldToChunk(candidate)) &&
            blocks.GetBlock(candidate) != BLOCK_AIR)
        {
          pos = candidate;
          found = true;
          break;
        }
      }
    if (!found)
      throw std::runtime_error("no nearby loaded terrain in progress fixture");
    const auto before = blocks.GetBlock(pos);
    const bool useStone = before != stone;
    if (!world.ReplaceBlockAt(pos, useStone ? "stone" : "sand") ||
        blocks.GetBlock(pos) != (useStone ? stone : sand))
      throw std::runtime_error("progress terrain edit failed");
    auto *items = world.GetPlayerInventory(world.GetCurrentUser());
    if (!items)
      throw std::runtime_error("missing progress inventory for save");
    items->AddItem("stone", 2);
    // A vacant selection is intentionally reset on entering the game.
    // Exercise persistence of a selection the player can actually use.
    for (size_t i = 0; i < UCreatureInventory::kSlotCount; ++i)
    {
      const auto &entry = items->GetSlot(i);
      if (!entry.empty && entry.Id == "stone" && !entry.IsCatalogReference())
      {
        items->SetActiveSlot(i / UCreatureInventory::kSlotsPerRow,
                             i % UCreatureInventory::kSlotsPerRow);
        break;
      }
    }
    if (!items->GetActiveEntryRef())
      throw std::runtime_error("progress fixture needs a populated slot");
    const auto edited = Inventory(world);
    struct Progress final : IUProgressSink
    {
      void Begin(WorldOperationKind) override {}
      void Report(const std::string &, float, const std::string &, int, int) override {}
      void End(bool, const std::string &) override {}
    } progress;
    const auto start = std::chrono::steady_clock::now();
    world.BeginCooperativeSave(folder.string());
    while (!world.TickCooperativeSave(progress,64))
      if (std::chrono::steady_clock::now() - start > std::chrono::seconds(120))
        throw std::runtime_error("progress save timeout");
    if (!world.GetCooperativeSaveError().empty() || world.HasActiveCooperativeOperation())
      throw std::runtime_error("cooperative progress save failed: " + world.GetCooperativeSaveError());
    Write("saved.json",{{"eye",{eye.x,eye.y,eye.z}}, {"movement",glm::length(eye-origin)},
                        {"inventory",edited}, {"cell",{pos.x,pos.y,pos.z}},
                        {"before",before}, {"block",blocks.GetBlock(pos)}});
  }
};
} // namespace cutum
