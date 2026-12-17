#pragma once

#include <cstddef>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cutum::visual_cache
{
// Per-table metadata budgets. These never decide whether a model may load.
inline constexpr std::size_t MaxWeakKeys = 4096;
inline constexpr std::size_t MaxFailedKeys = 1024;
inline constexpr std::size_t MaxItemAliases = 8192;

inline constexpr std::size_t MaxStrongKeys = 4096;
inline constexpr std::size_t MaxStrongBytes = 64 * 1024 * 1024;
inline constexpr std::size_t MaxUploads = 256;
inline constexpr std::size_t MaxUploadBytes = 64 * 1024 * 1024;

constexpr bool FitsUpload(std::size_t vertices, std::size_t indices)
{
  return vertices <= MaxUploadBytes && indices <= MaxUploadBytes - vertices;
}

// Under the owner mutex, a concurrent publication wins even at capacity.
// A miss at capacity leaves the decoded value with the caller.
template<class Table>
auto PublishStrong(Table &table, const std::string &key, const typename Table::mapped_type &asset,
                   std::size_t &used, std::size_t charge)
{
  if (table.size() >= MaxStrongKeys || used > MaxStrongBytes || charge > MaxStrongBytes - used)
    return table.find(key);
  const auto [it, inserted] = table.try_emplace(key, asset);
  if (inserted)
    used += charge;
  return it;
}

// Called under the cache mutex after resolving any concurrent winner.
// On saturation reclaim dead coallocations in one pass. If every entry
// is live, the caller still receives its decoded model without a cache key.
template<class Table, class Asset>
void PublishWeak(Table &table, const std::string &key, const Asset &asset)
{
  if (table.size() >= MaxWeakKeys)
  {
    for (auto it = table.begin(); it != table.end();)
    {
      if (it->second.expired())
        it = table.erase(it);
      else
        ++it;
    }
  }
  if (table.size() < MaxWeakKeys)
    table.emplace(key, asset);
}

inline bool RememberFailure(std::unordered_set<std::string> &failed, const std::string &key)
{
  if (failed.find(key) != failed.end())
    return false;
  if (failed.size() >= MaxFailedKeys)
    failed.erase(failed.begin());
  return failed.insert(key).second;
}

inline void RememberAlias(std::unordered_map<std::string, std::string> &aliases,
                          const std::string &spelling, const std::string &key)
{
  if (aliases.size() < MaxItemAliases)
    aliases.emplace(spelling, key);
}
} // namespace cutum::visual_cache
