#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{
enum class TerrainCreationCell : unsigned { Geometry, DecodedAir, Count };

// Every declaration precedes a possibly fallible terrain creation. One new
// slice can introduce at most one horizontal column. Refused/repeated slice
// attempts intentionally remain conservative until the real world is cleared.
// This is a producer contribution, not a configured global admission ceiling.
struct TerrainCreationSource
{
  const void *manager{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t input_revision{},epoch{},revision{};
  std::array<uint64_t,2> declarations{};
  unsigned covered{};
  bool overflow{};
  bool Complete() const noexcept
  {return manager&&!clock.expired()&&epoch&&revision&&covered==3&&!overflow&&
    declarations[0]<=UINT64_MAX-declarations[1];}
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return Complete()?std::optional<uint64_t>{declarations[0]+declarations[1]}:std::nullopt;}
  bool Same(const TerrainCreationSource &s) const noexcept
  {
    return manager==s.manager&&!clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&
      input_revision==s.input_revision&&epoch==s.epoch&&revision==s.revision&&
      declarations==s.declarations&&covered==s.covered&&overflow==s.overflow;
  }
};

class TerrainCreationState
{
public:
  void Declare(TerrainCreationCell cell) noexcept
  {
    Advance(Revision);
    const auto index=static_cast<unsigned>(cell);
    if(index>=Declarations.size()){Overflow=true;return;}
    Advance(Declarations[index]);
  }
  void Cleared() noexcept
  {
    Advance(Epoch);Advance(Revision);
    Declarations={};
    // Revision/epoch exhaustion cannot be repaired by erasing live data.
    Overflow=Epoch==UINT64_MAX||Revision==UINT64_MAX;
  }
  uint64_t Get(TerrainCreationCell cell) const noexcept
  {return Declarations[static_cast<unsigned>(cell)];}
  uint64_t GetEpoch() const noexcept {return Epoch;}
  uint64_t GetRevision() const noexcept {return Revision;}
  bool HasOverflow() const noexcept {return Overflow;}
private:
  void Advance(uint64_t &value) noexcept
  {if(value==UINT64_MAX)Overflow=true;else ++value;}
  std::array<uint64_t,2> Declarations{};
  uint64_t Epoch{1},Revision{1};
  bool Overflow{};
};
}
