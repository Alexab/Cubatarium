#pragma once
#include <cstdint>
#include <optional>

namespace cutum
{
// Published only at real input admission,never reconstructed by a getter.
class ColumnCountAdmissionState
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
  void TightenAfterSweep(uint64_t ceiling) noexcept
  {
    if(!ColumnsUpper()||ceiling==UINT64_MAX)return;
    Advance();if(ceiling<Upper)Upper=ceiling;
  }
  uint64_t GetRevision() const noexcept {return Revision;}
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return Revision!=UINT64_MAX&&Upper!=UINT64_MAX?std::optional<uint64_t>{Upper}:std::nullopt;}
private:
  void Advance() noexcept {if(Revision!=UINT64_MAX)++Revision;}
  uint64_t Upper{},Revision{1};
};
}
