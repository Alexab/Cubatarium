#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>

namespace cutum
{
enum class ColumnRecordBirthCell : unsigned { Raw, Intent, Stage, Emerge, Desired, Visual, Publish, Stall, FaceDebt, FaceMask, ClearDebt, Count };

struct ColumnRecordBirthInput
{
  glm::ivec2 column{0};
  ColumnRecordBirthCell api{ColumnRecordBirthCell::Raw};
  int value{},secondary{},priority{};
  uint64_t epoch{};
  bool scan_full_focus{};
  bool Same(const ColumnRecordBirthInput &s) const noexcept
  {return column==s.column&&api==s.api&&value==s.value&&secondary==s.secondary&&priority==s.priority&&epoch==s.epoch&&scan_full_focus==s.scan_full_focus;}
};

// Actual declarations precede each new-key allocation attempt. Counts remain
// conservative after refusal/erase and reset only after the actual store clear.
// This common creation contribution is not the final semantic producer domain,
// a configured future admission ceiling or global N.
struct ColumnRecordBirthSource
{
  const void *store{},*world{},*manager{};
  std::weak_ptr<const uint64_t> clock;
  std::array<uint64_t,11> declarations{};
  ColumnRecordBirthInput last;
  uint64_t frame{},input_revision{},epoch{},revision{},last_frame{};
  size_t live_nodes{}; // consistency check only;never the source upper bound
  unsigned covered{};
  bool bound{},overflow{},has_last{};
  std::optional<uint64_t> AttemptsUpper() const noexcept
  {
    if(!store||!world||!manager||clock.expired()||!bound||overflow||covered!=2047||!epoch||epoch==UINT64_MAX||
       !revision||revision==UINT64_MAX||frame==UINT64_MAX)return std::nullopt;
    uint64_t total=0;
    for(const auto n:declarations){if(n>UINT64_MAX-total)return std::nullopt;total+=n;}
    return total>=live_nodes?std::optional<uint64_t>{total}:std::nullopt;
  }
  bool Known() const noexcept {return AttemptsUpper().has_value();}
  std::optional<size_t> NodeBytesUpper() const noexcept
  {
    const auto n=AttemptsUpper();
    if(!n||*n>=SIZE_MAX/304)return std::nullopt;
    return (static_cast<size_t>(*n)+1)*304;
  }
  bool Same(const ColumnRecordBirthSource &s) const noexcept
  {
    return store==s.store&&world==s.world&&manager==s.manager&&!clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&
      declarations==s.declarations&&last.Same(s.last)&&frame==s.frame&&input_revision==s.input_revision&&epoch==s.epoch&&
      revision==s.revision&&last_frame==s.last_frame&&live_nodes==s.live_nodes&&covered==s.covered&&bound==s.bound&&overflow==s.overflow&&has_last==s.has_last;
  }
};

// Fixed inline state,including borrowed actual-world binding. No extra owner
// node/control block or callback allocation is created for the record store.
struct ColumnRecordBirthState
{
  const void *world{},*manager{};
  const uint64_t *frame{};
  std::weak_ptr<const uint64_t> clock;
  std::array<uint64_t,11> declarations{};
  ColumnRecordBirthInput last;
  uint64_t epoch{1},revision{1},last_frame{};
  bool overflow{},has_last{};
  void Advance(uint64_t &v) noexcept {if(v==UINT64_MAX)overflow=true;else ++v;}
  void Declare(const ColumnRecordBirthInput &input) noexcept
  {
    Advance(revision);last=input;has_last=true;last_frame=frame&&!clock.expired()?*frame:0;
    const auto i=static_cast<unsigned>(input.api);
    if(i>=declarations.size()){overflow=true;return;}
    Advance(declarations[i]);
  }
  void Cleared() noexcept
  {
    Advance(epoch);Advance(revision);declarations={};last={};has_last=false;last_frame=0;
    overflow=epoch==UINT64_MAX||revision==UINT64_MAX;
  }
};
}
