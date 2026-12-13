#pragma once
#include <array>
#include <cstdint>
#include <mutex>

namespace cutum
{
// Before parsing until all local owners unwind, including rejected loads.
// A projection overlapping even a completed load has to be rebuilt.
class WorldGenBuildLifetime
{
public:
  enum class Kind { Pack, Features, Refs, Apply, Merge, Prefabs, Rebind, Textures, Publish, Managed, Count };
  static constexpr size_t Kinds=static_cast<size_t>(Kind::Count);
  struct State
  {
    uint64_t revision{1};
    std::array<uint64_t,Kinds> active{},started{};
    bool Idle() const noexcept
    {
      for (auto count:active) if (count) return false;
      return revision!=0;
    }
    bool Current() const
    {
      const auto now=WorldGenBuildLifetime::Read();
      return Idle() && now.Idle() && revision==now.revision;
    }
  };
  explicit WorldGenBuildLifetime(Kind kind):index(static_cast<size_t>(kind))
  { Change(true); }
  ~WorldGenBuildLifetime() { Change(false); }
  WorldGenBuildLifetime(const WorldGenBuildLifetime &)=delete;
  WorldGenBuildLifetime &operator=(const WorldGenBuildLifetime &)=delete;
  static State Read()
  {
    std::lock_guard<std::mutex> guard(Lock);
    return Counts;
  }
  static constexpr size_t StaticBytes() {return sizeof(Lock)+sizeof(Counts);}
private:
  size_t index;
  static inline std::mutex Lock;
  static State Counts;
  void Change(bool begin)
  {
    std::lock_guard<std::mutex> guard(Lock);
    if (!Counts.revision || !++Counts.revision) return;
    if (index>=Counts.active.size()) {Counts.revision=0;return;}
    auto &n=Counts.active[index];
    if (begin) {++n;++Counts.started[index];}
    else if (n) --n;
    else Counts.revision=0;
  }
};
inline WorldGenBuildLifetime::State WorldGenBuildLifetime::Counts{};
using CatalogBuildLifetime=WorldGenBuildLifetime;
}
