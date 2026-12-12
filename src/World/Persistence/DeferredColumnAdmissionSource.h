#pragma once
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{
// Published only at real input admission,never reconstructed by a getter.
class DeferredColumnAdmissionState
{
public:
  void BeforeInput(uint64_t predecessor,uint64_t admitted) noexcept
  {
    Advance();
    if(Upper==UINT64_MAX||predecessor>Upper||admitted>=UINT64_MAX-predecessor)Upper=UINT64_MAX;
    else Upper=predecessor+admitted;
  }
  void Erased(bool empty) noexcept {Advance();if(empty)Upper=0;}
  void Cleared() noexcept {Advance();Upper=0;}
  uint64_t GetRevision() const noexcept {return Revision;}
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return Revision!=UINT64_MAX&&Upper!=UINT64_MAX?std::optional<uint64_t>{Upper}:std::nullopt;}
private:
  void Advance() noexcept {if(Revision!=UINT64_MAX)++Revision;}
  uint64_t Upper{},Revision{1};
};

struct DeferredColumnAdmissionSource
{
  const void *world{},*persistence{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t input_revision{},frame{},folder_revision{},revision{},upper{UINT64_MAX};
  bool bound{};
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    return bound&&world&&persistence&&!clock.expired()&&frame!=UINT64_MAX&&
        folder_revision!=UINT64_MAX&&revision&&revision!=UINT64_MAX&&upper!=UINT64_MAX?
        std::optional<uint64_t>{upper}:std::nullopt;
  }
  bool Same(const DeferredColumnAdmissionSource &s) const noexcept
  {
    return world==s.world&&persistence==s.persistence&&!clock.owner_before(s.clock)&&
        !s.clock.owner_before(clock)&&input_revision==s.input_revision&&frame==s.frame&&
        folder_revision==s.folder_revision&&revision==s.revision&&upper==s.upper&&bound==s.bound;
  }
};
}
