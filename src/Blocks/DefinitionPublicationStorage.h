#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace cutum
{
// One charge per immutable catalog, independent of the number of readers,
// storage aliases, or emission versions sharing its geometry lineage.
class DefinitionPublicationStorage
{
public:
  struct State
  {
    uint64_t revision{1};
    size_t count{},upper{},unknown{};
    bool Known() const noexcept { return revision && !unknown; }
    bool Current() const noexcept { return Known() && revision==Read().revision; }
    bool Add(size_t bytes) noexcept
    {
      if (!revision || !++revision || count==SIZE_MAX || bytes>SIZE_MAX-upper)
      { revision=0; return false; }
      ++count;
      if (!bytes) ++unknown;
      upper+=bytes;
      return true;
    }
  };
  static State Read() noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    return Live;
  }
  static constexpr size_t StaticBytes() noexcept { return sizeof(Lock)+sizeof(Live); }
  DefinitionPublicationStorage()=default;
  DefinitionPublicationStorage(const DefinitionPublicationStorage &)=delete;
  DefinitionPublicationStorage &operator=(const DefinitionPublicationStorage &)=delete;
  ~DefinitionPublicationStorage() { Reset(); }
  size_t Upper() const noexcept { return tag==SIZE_MAX ? 0 : tag; }
private:
  friend struct BlockDefinitionCatalog;
  friend class UBlockDefinitionStorage;
  // Zero is an ordinary, detached object. SIZE_MAX is an unknown publication.
  size_t tag{};
  static inline std::mutex Lock;
  static State Live;
  void Bind(size_t bytes) noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    if (tag) { Live.revision=0; return; }
    tag=bytes ? bytes : SIZE_MAX;
    Live.Add(Upper());
  }
  void Reset() noexcept
  {
    if (!tag) return;
    std::lock_guard<std::mutex> guard(Lock);
    const auto bytes=Upper();
    tag=0;
    if (!Live.revision || !++Live.revision || !Live.count || bytes>Live.upper ||
        (!bytes && !Live.unknown)) { Live.revision=0; return; }
    --Live.count;
    Live.upper-=bytes;
    if (!bytes) --Live.unknown;
  }
};
inline DefinitionPublicationStorage::State DefinitionPublicationStorage::Live{};
}
