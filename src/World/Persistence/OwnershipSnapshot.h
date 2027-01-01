#pragma once
#include <cstdint>
#include <cerrno>
#include <system_error>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include "World/IO/AtomicWorldFile.h"
#include "World/Persistence/OwnershipValidation.h"
#include <chrono>
#include <limits>
#include <string_view>
namespace cutum
{
inline nlohmann::json ReadOwnershipJson(const std::filesystem::path &path)
{
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error("Cannot read ownership snapshot: " +
                             path.string());
  return nlohmann::json::parse(in);
}
inline void WriteOwnershipJson(const std::filesystem::path &path,
                               const nlohmann::json &j)
{
  // Ownership files are metadata: always flushed before the replace.
  auto tmp = path;
  tmp += ".tmp";
  const std::string text = j.dump();
  WorldFileWriteStage stage = WorldFileWriteStage::None;
  const auto error = WriteWorldFileAtomically(
      path, tmp,
      [&](std::ostream &out) { out.write(text.data(), static_cast<std::streamsize>(text.size())); },
      WorldFileDurability::Flushed, &stage);
  if (!error)
    return;
  switch (stage)
  {
  case WorldFileWriteStage::Open:
    throw std::filesystem::filesystem_error("Cannot open ownership snapshot", tmp, error);
  case WorldFileWriteStage::Replace:
    throw std::filesystem::filesystem_error("Cannot commit ownership snapshot", tmp, path, error);
  default:
    throw std::filesystem::filesystem_error("Cannot write ownership snapshot", tmp, error);
  }
}
inline std::string OwnershipByteChecksum(const std::string &bytes)
{
  uint64_t hash = 14695981039346656037ull;
  for (unsigned char c : bytes)
  {
    hash ^= c;
    hash *= 1099511628211ull;
  }
  return std::to_string(hash);
}
inline std::string OwnershipChecksum(const nlohmann::json &users,
                                     const nlohmann::json &creatures)
{
  return OwnershipByteChecksum(users.dump() + creatures.dump());
}
inline bool OwnershipEnvelopeIntact(const nlohmann::json &j)
{
  return j.is_object() && j.contains("version") && j["version"] == 1 &&
         j.contains("generation") && ownership::Unsigned(j.at("generation")) &&
         j.at("generation") != 0 && j.at("generation") != UINT64_MAX &&
         j.contains("complete") && j["complete"] == true && j.contains("users") &&
         (j["users"].is_object() || j["users"].is_null()) &&
         j.contains("creatures") && j["creatures"].is_object() &&
         j["creatures"].contains("creatures") &&
         j["creatures"]["creatures"].is_array() &&
         j.contains("checksum") && j["checksum"] ==
             OwnershipChecksum(j["users"], j["creatures"]);
}
inline bool ValidOwnershipBundle(const nlohmann::json &j)
{
  if (!OwnershipEnvelopeIntact(j))
    return false;
  auto creatures = j.at("creatures");
  try
  {
    ownership::Validate(creatures, j.at("users"));
    return true;
  }
  catch (const std::exception &)
  {
    return false;
  }
}
inline nlohmann::json LoadOwnershipBundle(const std::filesystem::path &folder)
{
  nlohmann::json best;
  bool found = false;
  for (const char *name :
       {"ownership_snapshot.json", "ownership_snapshot.previous.json"})
  {
    const auto path = folder / name;
    if (!std::filesystem::exists(path))
      continue;
    found = true;
    try
    {
      auto j = ReadOwnershipJson(path);
      if (j.is_object() && j.contains("version"))
        ownership::Check(ownership::Unsigned(j.at("version")) && j.at("version") == 1,
                         "unsupported snapshot version");
      if (OwnershipEnvelopeIntact(j) &&
          (best.is_null() || j.at("generation").get<uint64_t>() >
                                 best.at("generation").get<uint64_t>()))
        best = std::move(j);
    }
    catch (const nlohmann::json::exception &)
    {
    }
  }
  ownership::Check(!found || !best.is_null(),
                   "Both ownership snapshot generations are invalid; recovery required");
  ownership::Check(best.is_null() || ValidOwnershipBundle(best),
                   "Ownership conflict in latest complete snapshot. Original files preserved.");
  return best;
}
inline void CommitOwnershipBundle(const std::filesystem::path &folder,
                                  const nlohmann::json &users,
                                  nlohmann::json creatures)
{
  const auto previous = LoadOwnershipBundle(folder);
  ownership::Check(!ownership::Validate(creatures, users),
                   "refusing to publish an invalid group");
  if (!previous.is_null())
    ownership::Check(previous.at("generation").get<uint64_t>() < UINT64_MAX-1,
                     "snapshot generation exhausted");
  const uint64_t generation =
      previous.is_null() ? 1 : previous.value("generation", uint64_t{0}) + 1;
  nlohmann::json bundle = {{"version", 1},
                           {"generation", generation},
                           {"users", users},
                           {"creatures", creatures},
                           {"checksum", OwnershipChecksum(users, creatures)},
                           {"complete", true}};
  if (!previous.is_null())
    WriteOwnershipJson(folder / "ownership_snapshot.previous.json", previous);
  // Verify a staged generation on disk before the single atomic commit.
  const auto next = folder / "ownership_snapshot.pending.json";
  WriteOwnershipJson(next, bundle);
  auto staged = ReadOwnershipJson(next);
  ownership::Check(staged == bundle && ValidOwnershipBundle(staged), "invalid staged snapshot");
  WriteOwnershipJson(folder / "ownership_snapshot.json", staged);
  std::error_code cleanup;
  std::filesystem::remove(next, cleanup);
}
inline void SaveOwnershipBundle(const std::filesystem::path &folder)
{
  auto users = ReadOwnershipJson(folder / "users.json");
  if (users.is_null())
    users = nlohmann::json::object();
  CommitOwnershipBundle(folder, users, ReadOwnershipJson(folder / "creatures.json"));
}
// A regular save must be recoverable even for a pre-snapshot world. Stage
// both files outside the live pair, then switch the generation before caches.
inline void PublishOwnershipSave(const std::filesystem::path &folder)
{
  const auto pendingUsers = folder / "users.pending.json";
  const auto pendingCreatures = folder / "creatures.pending.json";
  auto users = ReadOwnershipJson(pendingUsers);
  if (users.is_null())
    users = nlohmann::json::object();
  auto creatures = ReadOwnershipJson(pendingCreatures);
  CommitOwnershipBundle(folder, users, creatures);
  WriteOwnershipJson(folder / "users.json", users);
  WriteOwnershipJson(folder / "creatures.json", creatures);
  std::error_code cleanup;
  std::filesystem::remove(pendingUsers, cleanup);
  std::filesystem::remove(pendingCreatures, cleanup);
}

// Stage both members before writing either cache. The committed snapshot is
// the only publication point; an interrupted cache refresh is replayable.
struct OwnershipReadPlan
{
  using Json = nlohmann::json;
  Json users, creatures;
  bool recovery = false;
  bool needsMigrationBackup = false;
  std::filesystem::path backup;
};

inline std::string ReadOriginalBytes(const std::filesystem::path &file)
{
  std::ifstream input(file, std::ios::binary);
  if (!input)
    throw std::runtime_error("Cannot open recovery source: " + file.string());
  std::string bytes((std::istreambuf_iterator<char>(input)), {});
  if (input.bad() || bytes.size() != std::filesystem::file_size(file))
    throw std::runtime_error("Incomplete recovery source: " + file.string());
  return bytes;
}

inline std::filesystem::path BackupOwnership(const std::filesystem::path &folder)
{
  using namespace std::filesystem;
  const auto dst = folder / "ownership-backups" /
                   std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  ownership::Check(create_directories(dst), "could not create a fresh backup");
  nlohmann::json manifest = nlohmann::json::object();
  for (const char *name : {"users.json","creatures.json","ownership_snapshot.json",
                            "ownership_snapshot.previous.json","world_data.json"})
  {
    auto from = folder / name;
    if (!exists(from))
    {
      manifest[name] = nullptr;
      continue;
    }
    const auto original = ReadOriginalBytes(from);
    const auto to = dst / name;
    auto err = WriteWorldFileAtomically(to, to.string()+".tmp", [&](std::ostream &o) {
      o.write(original.data(), static_cast<std::streamsize>(original.size()));
    }, WorldFileDurability::Flushed);
    if (err)
      throw filesystem_error("Cannot back up original ownership data", to, err);
    ownership::Check(ReadOriginalBytes(to) == original, "backup verification failed");
    manifest[name] = {{"size",original.size()}, {"checksum", OwnershipByteChecksum(original)}};
  }
  WriteOwnershipJson(dst / "files.json", manifest);
  ownership::Check(ReadOwnershipJson(dst / "files.json") == manifest, "backup manifest mismatch");
  return dst;
}

inline bool ValidCachedUserField(std::string_view key, const nlohmann::json &value)
{
  const auto scalar = [](const nlohmann::json &v) {
    if (!v.is_number())
      return false;
    const double n = v.get<double>();
    constexpr double limit = (std::numeric_limits<float>::max)();
    return -limit <= n && n <= limit;
  };
  if (key == "yaw" || key == "pitch")
    return scalar(value);
  if (key == "position")
    return value.is_array() && value.size() == 3 && scalar(value[0]) &&
           scalar(value[1]) && scalar(value[2]);
  if (key == "human_appearance")
  {
    if (!value.is_object())
      return false;
    for (const char *name : {"body_variant", "hairstyle_id", "hair_color_id",
                             "skin_tone_id", "eye_color_id", "face_style_id",
                             "facial_hair_id", "top_id", "top_primary_color",
                             "top_accent_color", "bottom_id", "bottom_color",
                             "footwear_id", "footwear_color", "outerwear_id",
                             "outerwear_color", "headwear_accessory_id",
                             "back_accessory_id"})
      if (value.contains(name) && !value.at(name).is_string())
        return false;
    if (value.contains("height_scale") && !scalar(value.at("height_scale")))
      return false;
    return true;
  }
  return value.is_string();
}

inline OwnershipReadPlan ReadOwnershipPlan(const std::filesystem::path &folder)
{
  using Json = nlohmann::json;
  auto selected = LoadOwnershipBundle(folder);
  OwnershipReadPlan plan;
  const auto read = [&](const char *name) {
    if (!std::filesystem::exists(folder / name))
      return Json(nullptr);
    try { return ReadOwnershipJson(folder / name); }
    catch (const Json::exception &)
    {
      if (selected.is_null())
        throw;
      plan.recovery = true;
      return Json(nullptr);
    }
  };
  auto users = read("users.json");
  auto creatures = read("creatures.json");
  if (selected.is_null())
  {
    if (std::filesystem::exists(folder / "world_data.json"))
      ownership::Check(std::filesystem::exists(folder / "users.json") &&
                       std::filesystem::exists(folder / "creatures.json"),
                       "missing member of an established world");
    if (users.is_null())
    {
      ownership::Check(!std::filesystem::exists(folder / "users.json") ||
                       (creatures.is_object() && creatures.contains("creatures") &&
                        creatures.at("creatures").empty()), "null ownership map");
      users = Json::object();
    }
    if (creatures.is_null())
    {
      ownership::Check(!std::filesystem::exists(folder / "creatures.json"), "empty creature save");
      creatures = {{"creatures", Json::array()}};
    }
    plan.users = std::move(users);
    plan.creatures = std::move(creatures);
  }
  else
  {
    plan.users = selected["users"];
    plan.creatures = selected["creatures"];
    // Keep independently updated camera and appearance metadata, never mix
    // ownership keys or import unrelated users from a partial generation.
    if (users.is_object())
      for (auto it = plan.users.begin(); it != plan.users.end(); ++it)
        if (users.contains(it.key()) && users.at(it.key()).is_object())
          for (const char *key : {"position","yaw","pitch","human_appearance",
                                  "selected_skin_id","selected_appearance_type"})
          {
            auto &cached = users.at(it.key());
            if (!cached.contains(key))
              continue;
            if (ValidCachedUserField(key, cached.at(key)))
            {
              it.value()[key] = cached.at(key);
              continue;
            }
            // A malformed optional camera/appearance value must not poison
            // a complete generation. Normalize this key only in the temporary
            // comparison copy, keeping the strict ownership check below.
            plan.recovery = true;
            if (it.value().contains(key))
              cached[key] = it.value().at(key);
            else
              cached.erase(key);
          }
    auto latest = read("ownership_snapshot.json");
    // A generation selected after a failed commit must be republished once.
    plan.recovery |= latest != selected || creatures != plan.creatures ||
                     users != plan.users;
    if (latest != selected)
    {
      // A stale generation must not silently overwrite a different inventory.
      ownership::Check(users == plan.users && creatures == plan.creatures,
                       "previous generation differs from current files");
    }
  }
  plan.recovery |= ownership::Validate(plan.creatures, plan.users);
  // A legacy conversion needs the same verified originals as a repair.
  // Never publish the legacy data as if it were the converted inventory.
  const auto legacy = [](const Json &rows) {
    for (const auto &row : rows)
      if (row.value("inventory_version", 0) < 4)
        return true;
    return false;
  };
  plan.needsMigrationBackup = legacy(plan.users) || legacy(plan.creatures.at("creatures")) ||
                              plan.creatures.contains("world_physical_v1");
  return plan;
}

inline void PublishOwnershipRepair(const std::filesystem::path &folder, OwnershipReadPlan &plan)
{
  if (!plan.recovery)
    return;
  if (plan.backup.empty())
    plan.backup = BackupOwnership(folder);
  CommitOwnershipBundle(folder, plan.users, plan.creatures);
  WriteOwnershipJson(folder / "users.json", plan.users);
  WriteOwnershipJson(folder / "creatures.json", plan.creatures);
  auto verified = LoadOwnershipBundle(folder);
  ownership::Check(verified.at("users") == plan.users && verified.at("creatures") == plan.creatures,
                   "repair not committed");
}

inline void RestoreOwnershipBundle(const std::filesystem::path &folder)
{
  auto plan = ReadOwnershipPlan(folder);
  PublishOwnershipRepair(folder, plan);
}
} // namespace cutum
