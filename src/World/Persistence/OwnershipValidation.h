#pragma once
#include <nlohmann/json.hpp>
#include <limits>
#include <climits>
#include <string_view>
#include <stdexcept>
#include <system_error>
#include <string>
#include <unordered_set>

namespace cutum::ownership
{
using Json = nlohmann::json;

inline void Check(bool valid, const char *reason)
{
  if (!valid)
    throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                            std::string("Ownership recovery required: ") + reason);
}

// Never let json::value infer a narrower integer from a default or convert a float.
inline bool Unsigned(const Json &v)
{
  return v.is_number_unsigned() ||
         (v.is_number_integer() && v.get<int64_t>() >= 0);
}

inline uint64_t Number(const Json &v, bool allowZero = false)
{
  Check(Unsigned(v), "invalid integer identifier");
  const auto id = v.get<uint64_t>();
  Check((allowZero || id != 0) && id < UINT64_MAX - 1, "zero or exhausted identifier");
  return id;
}

inline void CheckStack(const Json &slot, bool physical, bool modern,
                       std::unordered_set<uint64_t> &instances)
{
  Check(slot.is_object(), "invalid item record");
  const auto key = physical ? "item" : "id";
  if (!physical && slot.value("empty", false))
  {
    Check(!slot.contains(key) || slot.at(key) == "", "item marked empty");
    return;
  }
  if (physical && slot.contains("creature") && Number(slot.at("creature"), true))
  {
    Check(!slot.contains("item") || slot.at("item") == "", "creature also holds a stack");
    return;
  }
  if (!modern && !slot.contains(key))
    return;
  Check(slot.contains(key) && slot.at(key).is_string() &&
        !slot.at(key).get_ref<const std::string &>().empty(), "missing item type");
  if (modern)
  {
    const auto &kind = slot.at("kind");
    if (physical)
      Check(Unsigned(kind) && (kind == 0 || kind == 4), "invalid physical item kind");
    else
    {
      Check(kind == "block" || kind == "object" || kind == "item" ||
            kind == "skin" || kind == "creature", "invalid item kind");
      Check(slot.at("form") == "finite" || slot.at("form") == "catalog",
            "invalid stack form");
    }
  }
  if (modern || slot.contains("count"))
    Check(Number(slot.at("count")) <= INT_MAX, "invalid item count");
  const auto instanceKey = physical ? "instance" : "instance_id";
  if (modern || slot.contains(instanceKey))
  {
    const auto id = Number(slot.at(instanceKey), !modern);
    if (id)
      Check(instances.insert(id).second, "item instance has multiple owners");
  }
  const auto units = physical ? "units" : "contents_units";
  if (slot.contains(units))
    Check(Number(slot.at(units), true) <= INT_MAX, "invalid container amount");
}

inline void CheckInventory(const Json &owner, std::unordered_set<uint64_t> &instances)
{
  const auto version = owner.contains("inventory_version") ?
      Number(owner.at("inventory_version"), true) : 0;
  Check(version <= 4, "unsupported inventory version");
  const bool modern = version == 4;
  if (version < 3)
  {
    for (const char *name : {"owned_slots","creative_slots","inventory_recovery",
                             "creative_recovery","creative_armor","creative_offhand"})
      Check(!owner.contains(name), "modern inventory without its version");
    if (owner.contains("storage"))
    {
      const auto &storage = owner.at("storage");
      Check(storage.is_object(), "invalid legacy storage");
      for (auto it = storage.begin(); it != storage.end(); ++it)
        Check(!it.key().empty() && ((it.value() == -1 && it.value().is_number_integer()) ||
               (Unsigned(it.value()) && it.value().get<uint64_t>() <= INT_MAX)),
              "invalid legacy quantity");
    }
    if (owner.contains("hotbars"))
    {
      const auto &bars = owner.at("hotbars");
      Check(bars.is_array(), "invalid legacy hotbars");
      for (const auto &bar : bars)
      {
        Check(bar.is_array(), "invalid legacy hotbar");
        for (const auto &slot : bar)
          Check(slot.is_object() && (!slot.contains("count") ||
                 (slot.at("count").is_number_integer() && (slot.at("count") == -1 ||
                   (Unsigned(slot.at("count")) && slot.at("count").get<uint64_t>() <= INT_MAX)))),
                "invalid legacy slot");
      }
    }
  }
  else
  {
    // The slot reader does not consume storage or hotbar mirrors. There is
    // no safe way to infer whether their contents duplicate the slots.
    if (owner.contains("storage"))
      Check(owner.at("storage").is_object() && owner.at("storage").empty(),
            "legacy storage alongside inventory slots");
    if (owner.contains("hotbars"))
      Check(owner.at("hotbars").is_array() && owner.at("hotbars").empty(),
            "legacy hotbars alongside inventory slots");
  }
  if (owner.contains("next_instance_id") || modern)
    (void)Number(owner.at("next_instance_id"));
  if (modern)
  {
    Check(Number(owner.at("active_bar"), true) < 4 &&
          Number(owner.at("active_slot"), true) < 10, "invalid active slot");
  }
  for (const char *name : {"owned_slots","creative_slots","equipped_armor",
                           "creative_armor","inventory_recovery","creative_recovery"})
  {
    if (!modern && !owner.contains(name))
      continue;
    const auto &items = owner.at(name);
    Check(items.is_array(), "invalid slot list");
    const auto field = std::string_view(name);
    if (modern && field.find("slots") != std::string_view::npos)
      Check(items.size() == 40, "incomplete inventory");
    if (field.find("armor") != std::string_view::npos)
    {
      // Only the pre-slot migration understands six pieces of equipment.
      // It sends the old middle pair to recovery. No reader consumes five.
      const bool legacySix = version < 3 && items.size() == 6;
      Check(modern ? items.size() == 4 : items.size() <= 4 || legacySix,
            "unsupported armor slot count");
    }
    for (const auto &item : items)
      CheckStack(item, false, modern, instances);
  }
  for (const char *name : {"equipped_offhand","creative_offhand"})
    if (modern || owner.contains(name))
      CheckStack(owner.at(name), false, modern, instances);
}

// Validate the complete graph in temporary JSON, before constructing the first actor.
// A lost optional group link can be detached without moving any property.
inline bool Validate(Json &creatures, const Json &users, bool checkLinks = true)
{
  Check(users.is_object(), "invalid user map");
  Check(creatures.is_object() && creatures.contains("creatures") &&
        creatures.at("creatures").is_array(), "invalid creature list");
  if (creatures.contains("format_version"))
    Check(Number(creatures.at("format_version"), true) <= 2, "unsupported creature version");
  std::unordered_set<uint64_t> entities, instances, bodies, carried, carriers;
  const bool multiUser = users.size() > 1;
  for (const auto &user : users)
  {
    Check(user.is_object(), "invalid player record");
    if (user.contains("player_creature_id"))
    {
      const auto id = Number(user.at("player_creature_id"),true);
      Check(!multiUser || id != 0, "multiple users require unique player_creature_id");
      Check(!id || entities.insert(id).second, "duplicate player identity");
      Check(id || !user.contains("owned_slots"), "missing inventory owner");
    }
    else
    {
      Check(!multiUser, "multiple users require unique player_creature_id");
    }
    Check(!user.contains("owned_slots") || user.contains("player_creature_id"), "missing player reference");
    CheckInventory(user, instances);
  }
  bool repaired = false;
  for (auto &row : creatures.at("creatures"))
  {
    Check(row.is_object() && row.contains("id"), "missing creature identity");
    Check(entities.insert(Number(row.at("id"))).second, "duplicate creature identity");
    Check(row.contains("type") && row.at("type").is_string() && row.at("type") != "",
          "missing creature type");
    CheckInventory(row, instances);
    const auto group = row.find("group_id");
    if (group != row.end() && (!Unsigned(*group) || group->get<uint64_t>() >= UINT64_MAX - 1))
    {
      row.erase("group_id");
      row.erase("group_order");
      repaired = true;
    }
  }
  const bool modern = creatures.contains("world_physical_v2");
  Check(!creatures.contains("physical_recovery") || modern || creatures.contains("world_physical_v1"),
        "physical recovery without its inventory");
  Check(!modern || !creatures.contains("world_physical_v1"), "ambiguous physical inventory");
  for (const auto *key : {"world_physical_v2","world_physical_v1","physical_recovery"})
  {
    if (!creatures.contains(key))
      continue;
    const auto &rows = creatures.at(key);
    Check(rows.is_array(), "invalid physical inventory");
    for (const auto &row : rows)
    {
      CheckStack(row, true, modern, instances);
      if (modern || row.contains("id"))
      {
        const auto id = Number(row.at("id"));
        Check(id < INT_MAX - 1 && bodies.insert(id).second, "invalid or duplicate physical body");
      }
      for (const char *field : {"carrier","creature"})
        if (row.contains(field))
        {
          const auto id = Number(row.at(field), true);
          Check(!id || !checkLinks || entities.count(id), "orphaned physical owner");
          if (id && std::string_view(field) == "carrier")
            Check(carriers.insert(id).second && row.value("creature", uint64_t{0}) != id,
                  "ambiguous carrier");
          if (id && std::string_view(field) == "creature")
            Check(carried.insert(id).second, "creature has multiple carriers");
        }
      for (const char *field : {"position","velocity","size"})
        if (modern || row.contains(field))
        {
          const auto &v = row.at(field);
          Check(v.is_array() && v.size()==3 && v[0].is_number() &&
                v[1].is_number() && v[2].is_number(), "invalid physical coordinates");
        }
    }
  }
  if (creatures.contains("block_states"))
  {
    const auto &bs = creatures.at("block_states");
    Check(bs.is_object(), "invalid block_states record");
    if (bs.contains("chests"))
    {
      const auto &chests = bs.at("chests");
      Check(chests.is_array(), "invalid block_states chests");
      for (const auto &chest : chests)
      {
        Check(chest.is_object(), "invalid chest record");
        Check(chest.contains("pos") && chest.at("pos").is_array() &&
                  chest.at("pos").size() == 3 && chest.at("pos")[0].is_number_integer() &&
                  chest.at("pos")[1].is_number_integer() &&
                  chest.at("pos")[2].is_number_integer(),
              "invalid chest coordinates");
        if (chest.contains("slots"))
        {
          const auto &slots = chest.at("slots");
          Check(slots.is_array(), "invalid chest slot list");
          for (const auto &slot : slots)
          {
            Check(slot.is_object(), "invalid chest slot");
            Check(slot.contains("slot") && Unsigned(slot.at("slot")) &&
                      slot.at("slot").get<uint64_t>() < 27,
                  "invalid chest slot index");
            Check(slot.contains("id") && slot.at("id").is_string() &&
                      !slot.at("id").get_ref<const std::string &>().empty(),
                  "missing chest item type");
            Check(slot.contains("count") && Number(slot.at("count")) <= INT_MAX,
                  "invalid chest item count");
            if (slot.contains("kind"))
            {
              const auto &kind = slot.at("kind");
              Check(kind == "block" || kind == "object" || kind == "item" ||
                        kind == "skin" || kind == "creature",
                    "invalid chest item kind");
            }
            if (slot.contains("instance_id"))
            {
              const auto id = Number(slot.at("instance_id"), true);
              if (id)
                Check(instances.insert(id).second, "item instance has multiple owners");
            }
            if (slot.contains("contents_units"))
              Check(Number(slot.at("contents_units"), true) <= INT_MAX,
                    "invalid chest container amount");
          }
        }
      }
    }
  }
  if (creatures.contains("dormant_bots"))
  {
    const auto &dormant = creatures.at("dormant_bots");
    Check(dormant.is_array(), "invalid dormant_bots list");
    for (const auto &rec : dormant)
    {
      Check(rec.is_object(), "invalid dormant bot record");
      if (rec.contains("original_id"))
      {
        const auto oid = Number(rec.at("original_id"), true);
        if (oid)
          Check(entities.insert(oid).second, "duplicate dormant creature identity");
      }
      if (rec.contains("inventory") && rec.at("inventory").is_object() &&
          !rec.at("inventory").empty())
      {
        CheckInventory(rec.at("inventory"), instances);
      }
    }
  }
  return repaired;
}
} // namespace cutum::ownership
