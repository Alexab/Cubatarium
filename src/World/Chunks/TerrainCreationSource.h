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
  TerrainCreationProducerScope(TerrainCreationState &state,TerrainCreationProducerKind kind,
      uint64_t predecessor,std::optional<uint64_t> admitted) noexcept;
  TerrainCreationState *State;
  uint64_t Epoch;
  TerrainCreationProducerKind Previous;
  bool PreviousUnsupported;
  bool PreviousUnmeasured;
  bool EnteredDepth;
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

// Borrowed prewrite interval certificate. The legacy source above keeps its
// original installed-attempt semantics and layout. This separate ceiling is
// captured at real input admission, never reconstructed by a passive getter.
struct TerrainAdmittedColumnSource
{
  TerrainCreationSource creation;
  uint64_t upper{UINT64_MAX};
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return creation.ProducerContextComplete()&&upper!=UINT64_MAX?std::optional<uint64_t>{upper}:std::nullopt;}
  bool Same(const TerrainAdmittedColumnSource &s) const noexcept
  {return upper==s.upper&&creation.Same(s.creation);}
};

class TerrainCreationState
{
public:
  TerrainCreationProducerScope BeginProducer(TerrainCreationProducerKind kind) noexcept
  {return TerrainCreationProducerScope(*this,kind,0,std::nullopt);}
  TerrainCreationProducerScope BeginProducer(TerrainCreationProducerKind kind,uint64_t predecessor,
      std::optional<uint64_t> admitted) noexcept
  {return TerrainCreationProducerScope(*this,kind,predecessor,admitted);}
  void Declare(TerrainCreationCell cell,bool new_horizontal,std::optional<uint64_t> resident_columns=std::nullopt) noexcept
  {
    Advance(Revision);
    const auto index=static_cast<unsigned>(cell);
    if(index>=Declarations.size()){Overflow=true;return;}
    Advance(Declarations[index]);
    if(new_horizontal)
    {
      // Consistency rejection only: actual data admission is unchanged. An
      // unmeasured/underdeclared writer may still install valid legacy data.
      if(!(NumericDepth&DepthMask)||(NumericDepth&Unmeasured)||!resident_columns||
         *resident_columns>=NumericUpper)NumericUpper=UINT64_MAX;
      if(Producer>TerrainCreationProducerKind::None&&Producer<TerrainCreationProducerKind::Unsupported)
        ProducerMask|=uint8_t(1u<<(unsigned(Producer)-1));
      else {UnscopedCold=true;NumericUpper=UINT64_MAX;}
    }
  }
  void Cleared() noexcept
  {
    Advance(Epoch);Advance(Revision);
    Declarations={};
    Producer=TerrainCreationProducerKind::None;ProducerMask=0;UnscopedCold=false;
    NumericUpper=0;NumericDepth=0;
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
  std::optional<uint64_t> AdmittedColumnsUpper() const noexcept
  {return !Overflow&&!(NumericDepth&Unmeasured)&&NumericUpper!=UINT64_MAX?
      std::optional<uint64_t>{NumericUpper}:std::nullopt;}
private:
  friend class TerrainCreationProducerScope;
  friend struct TerrainCreatorContextStateTest;
  friend struct TerrainAdmittedBoundProbe;
  static constexpr uint32_t Unmeasured=uint32_t{1}<<31,DepthMask=Unmeasured-1;
  void Advance(uint64_t &value) noexcept
  {if(value==UINT64_MAX)Overflow=true;else ++value;}
  std::array<uint64_t,2> Declarations{};
  uint64_t Epoch{1},Revision{1};
  uint64_t NumericUpper{};
  uint32_t NumericDepth{};
  bool Overflow{};
  TerrainCreationProducerKind Producer{};
  uint8_t ProducerMask{};
  bool UnscopedCold{};
};

inline TerrainCreationProducerScope::TerrainCreationProducerScope(TerrainCreationState &state,TerrainCreationProducerKind kind,
    uint64_t predecessor,std::optional<uint64_t> admitted) noexcept
  :State(&state),Epoch(state.Epoch),Previous(state.Producer),PreviousUnsupported((state.ProducerMask&0x40)!=0),
   PreviousUnmeasured((state.NumericDepth&TerrainCreationState::Unmeasured)!=0),EnteredDepth(false)
{
  state.Advance(state.Revision);
  state.Producer=kind>TerrainCreationProducerKind::None&&kind<=TerrainCreationProducerKind::Unsupported?kind:TerrainCreationProducerKind::Unsupported;
  if(state.Producer==TerrainCreationProducerKind::Unsupported)state.ProducerMask|=0x40;
  const auto depth=state.NumericDepth&TerrainCreationState::DepthMask;
  if(depth==TerrainCreationState::DepthMask)state.NumericUpper=UINT64_MAX;
  else {++state.NumericDepth;EnteredDepth=true;}
  if(!admitted||state.Producer==TerrainCreationProducerKind::Unsupported)
    state.NumericDepth|=TerrainCreationState::Unmeasured;
  else if(state.NumericUpper!=UINT64_MAX)
  {
    // At a root admission rebase from the actual BEFORE-call predecessor.
    // Nested calls must keep the parent's still outstanding contribution.
    const auto base=depth?state.NumericUpper:predecessor;
    if(predecessor>state.NumericUpper||*admitted>=UINT64_MAX-base)state.NumericUpper=UINT64_MAX;
    else state.NumericUpper=base+*admitted;
  }
}
inline TerrainCreationProducerScope::~TerrainCreationProducerScope()
{
  // Clearing the real owner retires an old scope; never restore its context
  // into the new creation interval,including at the same stack address.
  if(State->Epoch==Epoch)
  {
    const auto depth=State->NumericDepth&TerrainCreationState::DepthMask;
    if(State->Overflow){State->NumericUpper=UINT64_MAX;State->NumericDepth=0;}
    else
    {
      if(EnteredDepth&&!depth)State->NumericUpper=UINT64_MAX;
      State->NumericDepth=(depth-(EnteredDepth&&depth?1u:0u))|
          (PreviousUnmeasured?TerrainCreationState::Unmeasured:0u);
    }
    State->Producer=State->Overflow?TerrainCreationProducerKind::None:Previous;
    State->ProducerMask=uint8_t((State->ProducerMask&0x3f)|(!State->Overflow&&PreviousUnsupported?0x40:0));
    State->Advance(State->Revision);
  }
}
}
