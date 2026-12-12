#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{
enum class TerrainCreationCell : unsigned { Geometry, DecodedAir, Count };
enum class TerrainCreationProducerKind : uint8_t
{ None, PublicEdit, Streamer, Scheduler, Io, Cooperative, Buffer, Unsupported };

class TerrainCreationState;
class TerrainCreationProducerScope
{
public:
  TerrainCreationProducerScope(const TerrainCreationProducerScope &)=delete;
  TerrainCreationProducerScope &operator=(const TerrainCreationProducerScope &)=delete;
  ~TerrainCreationProducerScope();
private:
  friend class TerrainCreationState;
  TerrainCreationProducerScope(TerrainCreationState &state,TerrainCreationProducerKind kind) noexcept;
  TerrainCreationState *State;
  uint64_t Epoch;
  TerrainCreationProducerKind Previous;
  bool PreviousUnsupported;
};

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
  TerrainCreationProducerKind producer_kind{};
  uint8_t producer_mask{};
  bool unscoped_cold_creation{};
  static constexpr uint8_t ProducerContextCovered=0x80;
  // Low six bits record observed kinds;0x40 keeps an unsupported ancestor
  // visible through nested known calls.0x80 marks a populated snapshot row.
  bool Complete() const noexcept
  {return manager&&!clock.expired()&&epoch&&revision&&covered==3&&!overflow&&
    declarations[0]<=UINT64_MAX-declarations[1];}
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return Complete()?std::optional<uint64_t>{declarations[0]+declarations[1]}:std::nullopt;}
  // Qualitative caller evidence only. Existing ColumnsUpper remains the
  // installed contribution; this predicate supplies no future numeric cap.
  bool ProducerContextComplete() const noexcept
  {return Complete()&&(producer_mask&ProducerContextCovered)&&!(producer_mask&0x40)&&
    producer_kind<TerrainCreationProducerKind::Unsupported&&!unscoped_cold_creation;}
  bool Same(const TerrainCreationSource &s) const noexcept
  {
    return manager==s.manager&&!clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&
      input_revision==s.input_revision&&epoch==s.epoch&&revision==s.revision&&
      declarations==s.declarations&&covered==s.covered&&overflow==s.overflow&&
      producer_kind==s.producer_kind&&producer_mask==s.producer_mask&&unscoped_cold_creation==s.unscoped_cold_creation;
  }
};

class TerrainCreationState
{
public:
  TerrainCreationProducerScope BeginProducer(TerrainCreationProducerKind kind) noexcept
  {return TerrainCreationProducerScope(*this,kind);}
  void Declare(TerrainCreationCell cell,bool new_horizontal) noexcept
  {
    Advance(Revision);
    const auto index=static_cast<unsigned>(cell);
    if(index>=Declarations.size()){Overflow=true;return;}
    Advance(Declarations[index]);
    if(new_horizontal)
    {
      if(Producer>TerrainCreationProducerKind::None&&Producer<TerrainCreationProducerKind::Unsupported)
        ProducerMask|=uint8_t(1u<<(unsigned(Producer)-1));
      else UnscopedCold=true;
    }
  }
  void Cleared() noexcept
  {
    Advance(Epoch);Advance(Revision);
    Declarations={};
    Producer=TerrainCreationProducerKind::None;ProducerMask=0;UnscopedCold=false;
    // Revision/epoch exhaustion cannot be repaired by erasing live data.
    Overflow=Epoch==UINT64_MAX||Revision==UINT64_MAX;
  }
  uint64_t Get(TerrainCreationCell cell) const noexcept
  {return Declarations[static_cast<unsigned>(cell)];}
  uint64_t GetEpoch() const noexcept {return Epoch;}
  uint64_t GetRevision() const noexcept {return Revision;}
  bool HasOverflow() const noexcept {return Overflow;}
  TerrainCreationProducerKind GetProducer() const noexcept {return Producer;}
  uint8_t GetProducerMask() const noexcept {return ProducerMask;}
  bool HasUnscopedColdCreation() const noexcept {return UnscopedCold;}
private:
  friend class TerrainCreationProducerScope;
  friend struct TerrainCreatorContextStateTest;
  void Advance(uint64_t &value) noexcept
  {if(value==UINT64_MAX)Overflow=true;else ++value;}
  std::array<uint64_t,2> Declarations{};
  uint64_t Epoch{1},Revision{1};
  bool Overflow{};
  TerrainCreationProducerKind Producer{};
  uint8_t ProducerMask{};
  bool UnscopedCold{};
};

inline TerrainCreationProducerScope::TerrainCreationProducerScope(TerrainCreationState &state,TerrainCreationProducerKind kind) noexcept
  :State(&state),Epoch(state.Epoch),Previous(state.Producer),PreviousUnsupported((state.ProducerMask&0x40)!=0)
{
  state.Advance(state.Revision);
  state.Producer=kind>TerrainCreationProducerKind::None&&kind<=TerrainCreationProducerKind::Unsupported?kind:TerrainCreationProducerKind::Unsupported;
  if(state.Producer==TerrainCreationProducerKind::Unsupported)state.ProducerMask|=0x40;
}
inline TerrainCreationProducerScope::~TerrainCreationProducerScope()
{
  // Clearing the real owner retires an old scope; never restore its context
  // into the new creation interval,including at the same stack address.
  if(State->Epoch==Epoch)
  {
    State->Producer=State->Overflow?TerrainCreationProducerKind::None:Previous;
    State->ProducerMask=uint8_t((State->ProducerMask&0x3f)|(!State->Overflow&&PreviousUnsupported?0x40:0));
    State->Advance(State->Revision);
  }
}
}
