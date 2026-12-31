#pragma once

#include "World/Math/BlockTypes.h"
#include "World/IO/WorldMetadataJson.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cutum
{
// Retrying the same catalog cannot repair ambiguous identifiers. Keep this
// error distinct from transient I/O failures in the cooperative save loop.
struct BlockIdTableError : std::system_error
{
  explicit BlockIdTableError(const std::string &message)
      : std::system_error(std::make_error_code(std::errc::invalid_argument), message) {}
};

// Chunk files store numeric block ids. The per-world table `block_ids.json`
// names every id a world's chunk files may contain, so the world's id space
// stays fixed when the resource-pack catalog changes. A world whose table
// matches the runtime catalog needs no remap at all and its chunk bytes stay
// exactly as before; only a mismatch installs a BlockIdRemap.
struct BlockIdRemap
{
  std::array<BlockId, 65536> to_runtime{};
  std::array<BlockId, 65536> to_disk{};

  BlockId ToRuntime(BlockId disk) const noexcept { return to_runtime[disk]; }
  // A legacy ID absent from the table may keep its numeric meaning only
  // if neither side of the identity mapping has since been claimed.
  bool Decode(BlockId disk, BlockId &runtime) const noexcept
  {
    runtime = to_runtime[disk];
    return to_disk[runtime] == disk;
  }

  BlockId ToDisk(BlockId runtime) const
  {
    const BlockId disk = to_disk[runtime];
    if (to_runtime[disk] != runtime)
      throw BlockIdTableError("A block conflicts with the saved block ID table.");
    return disk;
  }
};

struct BlockIdTable
{
  static constexpr int kFormatVersion = 1;
  static constexpr const char *kFileName = "block_ids.json";

  // Disk id -> registry name. AIR (0) is implicit and never listed.
  std::map<BlockId, std::string> names;

  bool operator==(const BlockIdTable &other) const { return names == other.names; }

  std::string ToJson() const
  {
    nlohmann::json blocks = nlohmann::json::object();
    for (const auto &[id, name] : names)
      blocks[std::to_string(id)] = name;
    nlohmann::json body;
    body["format_version"] = kFormatVersion;
    body["blocks"] = std::move(blocks);
    return body.dump(1);
  }

  /// nullopt for a malformed or newer table; the caller must not guess ids.
  static std::optional<BlockIdTable> FromJson(const std::string &text)
  {
    try
    {
      const auto body = ParseWorldMetadata(text);
      if (!body.contains("format_version") ||
          !body["format_version"].is_number_integer() ||
          body["format_version"] != kFormatVersion || !body.contains("blocks") ||
          !body["blocks"].is_object())
        return std::nullopt;
      BlockIdTable table;
      std::unordered_set<std::string> names;
      for (auto it = body["blocks"].begin(); it != body["blocks"].end(); ++it)
      {
        BlockId id = 0;
        const auto &key = it.key();
        const auto end = key.data() + key.size();
        const auto parsed = std::from_chars(key.data(), end, id);
        if (parsed.ec != std::errc{} || parsed.ptr != end || id == BLOCK_AIR ||
            key.front() == '0' || !it.value().is_string())
          return std::nullopt;
        const auto &name = it.value().get_ref<const std::string &>();
        if (name.empty() || !names.insert(name).second)
          return std::nullopt;
        table.names.emplace(id, name);
      }
      return table;
    }
    catch (const std::exception &)
    {
      return std::nullopt;
    }
  }
};

struct BlockIdTableResolution
{
  BlockIdTable table;
  // Null when every listed disk id equals its runtime id (the common case).
  std::shared_ptr<const BlockIdRemap> remap;
  bool table_changed{false};
  size_t remapped_ids{0}, placeholder_ids{0}, added_ids{0};
};

/// Resolves the stored table against the runtime catalog (`runtime`: id and
/// registry name of every non-AIR block). Names the catalog no longer has get
/// an id from `placeholder` (a synthetic block that keeps the name, so the
/// next save writes it back); runtime blocks missing from the table are added
/// at their runtime id when that disk id is free. Without a stored table the
/// world's ids are taken as the runtime ids (the only possible reading of a
/// save written before tables existed).
inline BlockIdTableResolution
ResolveBlockIdTable(const std::optional<BlockIdTable> &stored,
                    const std::vector<std::pair<BlockId, std::string>> &runtime,
                    const std::function<BlockId(const std::string &)> &placeholder)
{
  BlockIdTableResolution out;
  out.table = stored ? *stored : BlockIdTable{};
  out.table_changed = !stored;
  std::unordered_map<std::string, BlockId> runtime_by_name;
  for (const auto &[id, name] : runtime)
    if (id != BLOCK_AIR && !name.empty())
      if (!runtime_by_name.emplace(name, id).second)
        throw BlockIdTableError("Ambiguous block name in the active catalog: " + name);

  auto remap = std::make_shared<BlockIdRemap>();
  for (size_t i = 0; i < remap->to_runtime.size(); ++i)
    remap->to_runtime[i] = remap->to_disk[i] = static_cast<BlockId>(i);
  std::vector<bool> disk_used(65536, false), runtime_bound(65536, false);
  disk_used[BLOCK_AIR] = runtime_bound[BLOCK_AIR] = true;
  bool identity = true;

  for (const auto &[disk, name] : out.table.names)
  {
    disk_used[disk] = true;
    BlockId id = BLOCK_AIR;
    if (const auto found = runtime_by_name.find(name); found != runtime_by_name.end())
      id = found->second;
    else if (placeholder)
    {
      id = placeholder(name);
      if (std::any_of(runtime.begin(), runtime.end(),
                      [id](const auto &entry) { return entry.first == id; }))
        throw BlockIdTableError("A saved block conflicts with the active catalog: " + name);
      ++out.placeholder_ids;
    }
    if (id == BLOCK_AIR || runtime_bound[id])
      throw BlockIdTableError("Cannot safely resolve a saved block name: " + name);
    remap->to_runtime[disk] = id;
    remap->to_disk[id] = disk;
    runtime_bound[id] = true;
    if (id != disk)
    {
      identity = false;
      ++out.remapped_ids;
    }
  }

  std::vector<std::pair<BlockId, std::string>> missing;
  for (const auto &entry : runtime)
    if (entry.first != BLOCK_AIR && !runtime_bound[entry.first])
      missing.push_back(entry);
  std::sort(missing.begin(), missing.end());
  size_t next_free = 1;
  for (const auto &[id, name] : missing)
  {
    BlockId disk = id;
    if (disk_used[disk])
    {
      while (next_free < disk_used.size() && disk_used[next_free])
        ++next_free;
      if (next_free >= disk_used.size())
        throw BlockIdTableError("The world block ID table is full.");
      disk = static_cast<BlockId>(next_free);
    }
    disk_used[disk] = runtime_bound[id] = true;
    out.table.names.emplace(disk, name);
    out.table_changed = true;
    ++out.added_ids;
    remap->to_runtime[disk] = id;
    remap->to_disk[id] = disk;
    if (disk != id)
    {
      identity = false;
      ++out.remapped_ids;
    }
  }
  if (!identity)
    out.remap = std::move(remap);
  return out;
}
} // namespace cutum
