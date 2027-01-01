#include "World/Persistence/OwnershipSnapshot.h"
#include "Game/Physics/ThrowSettings.h"
#include <chrono>
#include <iostream>
using namespace cutum;
int main()
{
  int errors = 0;
  auto check = [&](bool ok, const char *name)
  {
    if (!ok)
    {
      std::cerr << name << '\n';
      ++errors;
    }
  };
  const auto dir =
      std::filesystem::temp_directory_path() /
      ("cubatarium-ownership-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(dir);
  auto write = [&](int count, int drops)
  {
    using Json = nlohmann::json;
    Json inventory = {{"player_creature_id",1},{"inventory_version",3},
                      {"owned_slots",Json::array({{{"id","stone"},{"count",count},{"instance_id",100}}})},
                      {"human_appearance", {{"hair", "new"}}}};
    Json bodies = Json::array();
    if (drops)
      bodies.push_back({{"item","sand"},{"kind",0},{"id",1},{"instance",101},{"count",drops},
                        {"position",{0,1,2}},{"velocity",{0,0,0}},{"size",{1,1,1}}});
    WriteOwnershipJson(dir / "users.json", {{"player",inventory}});
    WriteOwnershipJson(dir / "creatures.json",
                       {{"creatures", Json::array()}, {"world_physical_v2", bodies}});
  };
  try
  {
    WriteOwnershipJson(dir / "users.json", nullptr);
    WriteOwnershipJson(dir / "creatures.json",
                       {{"creatures", nlohmann::json::array()}});
    SaveOwnershipBundle(dir);
    check(LoadOwnershipBundle(dir)["users"].is_object(),
          "empty new world has a valid empty ownership map");
    std::filesystem::remove(dir / "ownership_snapshot.json");
    write(5, 0);
    SaveOwnershipBundle(dir);
    write(2, 3);
    SaveOwnershipBundle(dir);
    check(LoadOwnershipBundle(dir)["generation"] == 2,
          "two generations committed");
    WriteOwnershipJson(dir / "ownership_snapshot.json", {{"complete", false}});
    write(999, 999);
    const auto rejects = [&](auto operation, const char *why) {
      try { operation(); check(false, why); }
      catch (const std::exception &) {}
    };
    rejects([&]{ RestoreOwnershipBundle(dir); }, "cannot prove safe rollback");
    write(5, 0);
    RestoreOwnershipBundle(dir);
    check(ReadOwnershipJson(dir / "users.json")["player"]["owned_slots"][0]["count"] == 5,
          "previous inventory verified and republished");
    check(ReadOwnershipJson(dir / "creatures.json")["world_physical_v2"].empty(),
          "restored world bodies match inventory generation");
    WriteOwnershipJson(dir / "ownership_snapshot.json.tmp", {{"complete", true}, {"generation", 999}});
    check(LoadOwnershipBundle(dir)["generation"] == 2, "uncommitted temporary file ignored");
    const auto valid = LoadOwnershipBundle(dir);
    auto bad = valid;
    bad["generation"] = 3;
    bad["creatures"]["creatures"] = nlohmann::json::array({{{"id",1},{"type","wolf"}}});
    bad["checksum"] = OwnershipChecksum(bad["users"], bad["creatures"]);
    WriteOwnershipJson(dir / "ownership_snapshot.json", bad);
    rejects([&]{ RestoreOwnershipBundle(dir); }, "valid checksum with duplicate player");
    WriteOwnershipJson(dir / "ownership_snapshot.json", valid);
    auto conflict = valid["creatures"];
    conflict["world_physical_v2"].push_back({{"item","stone"},{"kind",0},{"id",3},{"instance",100},{"count",1},
                                               {"position",{1,2,3}},{"velocity",{0,0,0}},{"size",{1,1,1}}});
    rejects([&]{ CommitOwnershipBundle(dir, valid["users"], conflict); }, "two owners of one item");
    auto noVersion = valid["users"];
    noVersion["player"].erase("inventory_version");
    rejects([&]{ CommitOwnershipBundle(dir, noVersion, valid["creatures"]); }, "modern slots in legacy inventory");
    {
      auto creatures = valid.at("creatures");
      nlohmann::json twoUsers = {
          {"p1", {{"player_creature_id", 1}}},
          {"p2", {{"player_creature_id", 2}}}};
      ownership::Validate(creatures, twoUsers);
      nlohmann::json dupUsers = {
          {"p1", {{"player_creature_id", 1}}},
          {"p2", {{"player_creature_id", 1}}}};
      rejects([&] { ownership::Validate(creatures, dupUsers); },
              "multiple users cannot share the same player_creature_id");
    }
    {
      using Json = nlohmann::json;
      const Json empty = {{"empty",true}};
      const Json item = {{"id","copper_arms"},{"count",1}};
      const auto accepted = [&](const Json &player) {
        auto creatures = valid.at("creatures");
        ownership::Validate(creatures, Json{{"player",player}});
      };
      for (int version : {0, 1, 2, 3})
      {
        Json player = {{"inventory_version",version},{"player_creature_id",1},
                       {"equipped_armor",Json(4, empty)}};
        accepted(player);
        auto &armor = player["equipped_armor"];
        armor.push_back(item);
        rejects([&]{ accepted(player); }, "fifth armor slot would be lost");
        armor.push_back(empty);
        if (version < 3)
          accepted(player);
        else
          rejects([&]{ accepted(player); }, "six-slot armor is pre-v3 only");
        armor.push_back(item);
        rejects([&]{ accepted(player); }, "seventh armor slot would be lost");
      }
      for (int version : {3, 4})
      {
        Json player = {{"inventory_version",version},{"player_creature_id",1},
                       {"active_slot",0},{"active_bar",0},{"next_instance_id",1},
                       {"owned_slots",Json(40,empty)},{"creative_slots",Json(40,empty)},
                       {"equipped_armor",Json(4,empty)},{"creative_armor",Json(4,empty)},
                       {"equipped_offhand",empty},{"creative_offhand",empty},
                       {"inventory_recovery",Json::array()},{"creative_recovery",Json::array()}};
        accepted(player);
        player["storage"] = {{"stone",7}};
        rejects([&]{ accepted(player); }, "unaccounted legacy storage alongside slots");
        player["storage"] = Json::object();
        player["hotbars"] = Json::array({Json::array({item})});
        rejects([&]{ accepted(player); }, "unaccounted legacy hotbars alongside slots");
        player["hotbars"] = Json::array();
        accepted(player);
        player["creative_armor"].push_back(empty);
        rejects([&]{ accepted(player); }, "extra creative armor slot");
      }
    }
    {
      using Json = nlohmann::json;
      const auto folder = dir / "bad-camera-cache";
      std::filesystem::create_directory(folder);
      auto users = valid.at("users");
      users["player"]["position"] = {1,2,3};
      users["player"]["yaw"] = 20;
      users["player"]["selected_skin_id"] = "original";
      CommitOwnershipBundle(folder, users, valid.at("creatures"));
      CommitOwnershipBundle(folder, users, valid.at("creatures"));
      WriteOwnershipJson(folder / "creatures.json", valid.at("creatures"));
      auto cached = users;
      cached["player"]["position"] = {0,nullptr,0};
      cached["player"]["yaw"] = nullptr;
      cached["player"]["pitch"] = 15;
      cached["player"]["selected_skin_id"] = false;
      cached["player"]["selected_appearance_type"] = Json::object();
      cached["player"]["human_appearance"] = {{"hairstyle_id",2}};
      WriteOwnershipJson(folder / "users.json", cached);
      users["player"]["pitch"] = 15;
      auto camera = ReadOwnershipPlan(folder);
      check(camera.recovery && camera.users == users, "restore invalid cached fields only");
      check(ValidCachedUserField("human_appearance",
                                 Json{{"body_variant", "female"},
                                      {"skin_tone_id", "tan"},
                                      {"top_id", "apron"},
                                      {"height_scale", 1.02}}),
            "v2 modular human_appearance cached fields are valid");
      check(!ValidCachedUserField("human_appearance",
                                  Json{{"height_scale", "tall"}}),
            "non-numeric height_scale rejected");
      check(!ValidCachedUserField("human_appearance",
                                  Json{{"skin_tone_id", 7}}),
            "non-string skin_tone_id rejected");
      check(ReadOwnershipJson(folder / "users.json") == cached, "read plan changed cache");
      WriteOwnershipJson(folder / "ownership_snapshot.json", {{"complete",false}});
      camera = ReadOwnershipPlan(folder);
      check(camera.recovery && camera.users == users, "previous generation with invalid camera");
      cached["player"]["owned_slots"][0]["count"] = 999;
      WriteOwnershipJson(folder / "users.json", cached);
      rejects([&]{ ReadOwnershipPlan(folder); }, "camera repair masked ownership mismatch");
      cached["player"]["owned_slots"] = users.at("player").at("owned_slots");
      WriteOwnershipJson(folder / "users.json", cached);
      PublishOwnershipRepair(folder, camera);
      check(ReadOwnershipJson(camera.backup / "users.json") == cached &&
            ReadOwnershipJson(folder / "users.json") == users && !ReadOwnershipPlan(folder).recovery,
            "camera repair is backed up and idempotent");
    }
    auto malformed = conflict;
    malformed["world_physical_v2"][0]["instance"] = 102;
    malformed["world_physical_v2"][0]["kind"] = 123;
    rejects([&]{ CommitOwnershipBundle(dir, valid["users"], malformed); }, "physical kind coerced");
    auto alone = dir / "missing-user";
    std::filesystem::create_directory(alone);
    WriteOwnershipJson(alone / "world_data.json", {{"world_name","established"}});
    WriteOwnershipJson(alone / "creatures.json", valid["creatures"]);
    rejects([&]{ ReadOwnershipPlan(alone); }, "missing users in an established world");
    auto legacy = dir / "legacy";
    std::filesystem::create_directory(legacy);
    auto broken = valid["creatures"];
    broken["creatures"].push_back({{"id",2},{"type","wolf"},{"group_id",nullptr}});
    WriteOwnershipJson(legacy / "creatures.json", broken);
    auto plan = ReadOwnershipPlan(legacy);
    check(plan.recovery && !plan.creatures["creatures"][0].contains("group_id"), "detach invalid group");
    const auto bytes = ReadOriginalBytes(legacy / "creatures.json");
    WriteOwnershipJson(legacy / "ownership-backups", "not a directory");
    rejects([&]{ PublishOwnershipRepair(legacy, plan); }, "failed backup must abort repair");
    check(ReadOriginalBytes(legacy / "creatures.json") == bytes &&
          !std::filesystem::exists(legacy / "ownership_snapshot.json"), "failed backup mutated files");
    std::filesystem::remove(legacy / "ownership-backups");
    std::filesystem::create_directory(legacy / "ownership_snapshot.pending.json.tmp");
    rejects([&]{ PublishOwnershipRepair(legacy, plan); }, "staging write failure must abort repair");
    check(ReadOriginalBytes(legacy / "creatures.json") == bytes &&
          ReadOriginalBytes(plan.backup / "creatures.json") == bytes, "backup not byte exact");
    std::filesystem::remove(legacy / "ownership_snapshot.pending.json.tmp");
    std::filesystem::create_directory(legacy / "creatures.json.tmp");
    rejects([&]{ PublishOwnershipRepair(legacy, plan); }, "interrupted cache refresh");
    check(LoadOwnershipBundle(legacy)["creatures"] == plan.creatures, "interrupted commit lost generation");
    std::filesystem::remove(legacy / "creatures.json.tmp");
    RestoreOwnershipBundle(legacy);
    check(!ReadOwnershipPlan(legacy).recovery, "recovery repeated on healthy world");
    WriteOwnershipJson(dir / "ownership_snapshot.previous.json", {{"complete", true}});
    WriteOwnershipJson(dir / "ownership_snapshot.json", {{"complete", false}});
    bool refused = false;
    try
    {
      LoadOwnershipBundle(dir);
    }
    catch (const std::runtime_error &)
    {
      refused = true;
    }
    check(refused, "invalid generations fail closed rather than mix sources");
  }
  catch (const std::exception &e)
  {
    std::cerr << e.what() << '\n';
    ++errors;
  }
  ThrowSettings rules;
  check(rules.Allows(ThrowCategory::Tool), "free default permits tools");
  rules.preset = ThrowPreset::Restricted;
  check(rules.Allows(ThrowCategory::Block) &&
            rules.Allows(ThrowCategory::Material) &&
            !rules.Allows(ThrowCategory::Food) &&
            !rules.Allows(ThrowCategory::General),
        "restricted categories");
  rules.preset = ThrowPreset::Custom;
  rules.allowed = 1u << static_cast<unsigned>(ThrowCategory::Food);
  nlohmann::json saved = rules;
  auto restored = saved.get<ThrowSettings>();
  check(restored.Allows(ThrowCategory::Food) &&
            !restored.Allows(ThrowCategory::Tool),
        "custom rules roundtrip");
  std::filesystem::remove_all(dir);
  return errors ? 1 : 0;
}
