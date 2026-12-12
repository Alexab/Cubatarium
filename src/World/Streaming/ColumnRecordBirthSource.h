#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <utility>
#include "World/Streaming/ColumnRecordNodeLayout.h"

namespace cutum
{
enum class ColumnRecordBirthCell : unsigned { Raw, Intent, Stage, Emerge, Desired, Visual, Publish, Stall, FaceDebt, FaceMask, ClearDebt, Count };

enum class ColumnRecordProducerKind : unsigned
{
  Unknown,WorldPending,WorldEmerge,WorldRenderReady,WorldFocusRepair,WorldSettledRepair,
  PlanEntry,PlanStall,PlanDarkRepair,PlanProgress,RelitSnapshot,RelitTerminal,
  FlowStage,FlowRetirement,FlowTruth,FlowWorldIntent,FlowTransfer,FlowEnqueue,FlowWork,FlowFocus,
  CoordinatorSoftHeld,CoordinatorLitCommitted,CoordinatorCommittedClear,CoordinatorFaceDebt,
  CoordinatorFaceMask,CoordinatorPublishProgress,CoordinatorPublishFollowup,CoordinatorFirstCoverage,CoordinatorNeighborDebt,Count
};

struct ColumnRecordProducerData
{
  ColumnRecordProducerKind kind{ColumnRecordProducerKind::Unknown};
  glm::ivec3 position{0};
  const void *world{},*owner{},*input{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t frame{},input_revision{},source_revision{},epoch{},incarnation{},light_revision{},protocol{},items{};
  int min_y{},max_y{};
  bool Same(const ColumnRecordProducerData &s) const noexcept
  {
    return kind==s.kind&&world==s.world&&owner==s.owner&&input==s.input&&position==s.position&&
      !clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&frame==s.frame&&input_revision==s.input_revision&&
      source_revision==s.source_revision&&epoch==s.epoch&&incarnation==s.incarnation&&light_revision==s.light_revision&&
      protocol==s.protocol&&items==s.items&&min_y==s.min_y&&max_y==s.max_y;
  }
};

// Each typed call selects exactly one horizontal key, even when the input
// describes several vertical sections. Visual is a direct store API only.
constexpr std::optional<ColumnRecordBirthCell> ColumnRecordProducerApi(
    ColumnRecordProducerKind kind) noexcept
{
  using Kind=ColumnRecordProducerKind;
  using Cell=ColumnRecordBirthCell;
  switch(kind)
  {
  case Kind::WorldPending:
  case Kind::WorldRenderReady:
  case Kind::WorldFocusRepair:
  case Kind::WorldSettledRepair:
  case Kind::PlanEntry:
  case Kind::PlanDarkRepair:
  case Kind::RelitSnapshot:
  case Kind::RelitTerminal:
  case Kind::FlowTruth:
  case Kind::FlowWork:
  case Kind::CoordinatorSoftHeld:
  case Kind::CoordinatorLitCommitted:
  case Kind::CoordinatorPublishFollowup: return Cell::Raw;
  case Kind::WorldEmerge: return Cell::Emerge;
  case Kind::PlanStall: return Cell::Stall;
  case Kind::PlanProgress:
  case Kind::CoordinatorPublishProgress: return Cell::Publish;
  case Kind::FlowStage:
  case Kind::FlowRetirement: return Cell::Stage;
  case Kind::FlowWorldIntent:
  case Kind::FlowTransfer:
  case Kind::FlowEnqueue: return Cell::Intent;
  case Kind::FlowFocus: return Cell::Desired;
  case Kind::CoordinatorCommittedClear:
  case Kind::CoordinatorFirstCoverage: return Cell::ClearDebt;
  case Kind::CoordinatorFaceDebt:
  case Kind::CoordinatorNeighborDebt: return Cell::FaceDebt;
  case Kind::CoordinatorFaceMask: return Cell::FaceMask;
  default: return std::nullopt;
  }
}

// Immutable observation of a real invocation. Input addresses are never
// dereferenced here and are not leases of a plan/snapshot past its call.
class ColumnRecordBirthProducer
{
public:
  ColumnRecordBirthProducer()=default;
  const ColumnRecordProducerData &View() const noexcept {return Data;}
  bool Same(const ColumnRecordBirthProducer &s) const noexcept {return Data.Same(s.Data);}
  bool Matches(const void *world,const std::weak_ptr<const uint64_t> &clock,uint64_t frame,
               uint64_t input_revision,uint64_t revision,glm::ivec2 column) const noexcept
  {
    return Data.kind>ColumnRecordProducerKind::Unknown&&Data.kind<ColumnRecordProducerKind::Count&&
      Data.world==world&&Data.world&&Data.owner&&Data.input&&!Data.clock.expired()&&
      !Data.clock.owner_before(clock)&&!clock.owner_before(Data.clock)&&Data.frame==frame&&frame!=UINT64_MAX&&
      Data.input_revision==input_revision&&Data.source_revision==revision&&revision&&revision!=UINT64_MAX&&
      glm::ivec2(Data.position.x,Data.position.z)==column;
  }
private:
  friend class UWorld;
  friend class UColumnFlowExecutor;
  friend class UChunkEmergeCoordinator;
  explicit ColumnRecordBirthProducer(ColumnRecordProducerData data) noexcept :Data(std::move(data)){}
  ColumnRecordProducerData Data;
};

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
  ColumnRecordBirthProducer producer;
  uint64_t producer_declarations{};
  uint64_t frame{},input_revision{},epoch{},revision{},last_frame{};
  size_t live_nodes{}; // consistency check only;never the source upper bound
  size_t node_request_bytes{}; // Actual admitted native map representation; snapshot only.
  uint64_t reserved_nodes{};
  bool untyped_nodes{};
  unsigned covered{};
  bool bound{},overflow{},has_last{},last_producer_valid{};
  std::optional<uint64_t> AttemptsUpper() const noexcept
  {
    if(!store||!world||!manager||clock.expired()||!bound||overflow||covered!=2047||!epoch||epoch==UINT64_MAX||
       !revision||revision==UINT64_MAX||frame==UINT64_MAX)return std::nullopt;
    uint64_t total=0;
    for(const auto n:declarations){if(n>UINT64_MAX-total)return std::nullopt;total+=n;}
    return total>=live_nodes?std::optional<uint64_t>{total}:std::nullopt;
  }
  bool Known() const noexcept {return AttemptsUpper().has_value();}
  // A single call can add at most one new key. Reserve before try_emplace,
  // including the transient allocator callback. Historical attempts never
  // increase the next call's footprint after a refusal or a retirement.
  std::optional<size_t> AdmissionBytesUpper(bool include_next_call=false) const noexcept
  {
    if(!Known()||!ColumnRecordNativeNodeProfileSupported()||node_request_bytes!=304||
       reserved_nodes<live_nodes||reserved_nodes-live_nodes>1||
       reserved_nodes>SIZE_MAX/node_request_bytes-1-size_t(include_next_call))
      return std::nullopt;
    return (static_cast<size_t>(reserved_nodes)+1+size_t(include_next_call))*node_request_bytes;
  }
  std::optional<uint64_t> TypedNodesUpper() const noexcept
  {
    if(untyped_nodes||!AdmissionBytesUpper())return std::nullopt;
    return reserved_nodes;
  }
  // Complete classification of declarations so far,not a future admission
  // envelope or a claim that the last plan/snapshot is still a live owner.
  std::optional<uint64_t> ProducerAttemptsUpper() const noexcept
  {
    const auto n=AttemptsUpper();
    if(!n||producer_declarations!=*n||(has_last&&!last_producer_valid))return std::nullopt;
    return n;
  }
  std::optional<size_t> NodeBytesUpper() const noexcept
  {
    const auto n=AttemptsUpper();
    if(!ColumnRecordNativeNodeProfileSupported()||node_request_bytes!=304||
       !n||*n>=SIZE_MAX/node_request_bytes)return std::nullopt;
    return (static_cast<size_t>(*n)+1)*node_request_bytes;
  }
  bool Same(const ColumnRecordBirthSource &s) const noexcept
  {
    return store==s.store&&world==s.world&&manager==s.manager&&!clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&
      declarations==s.declarations&&last.Same(s.last)&&frame==s.frame&&input_revision==s.input_revision&&epoch==s.epoch&&
      revision==s.revision&&last_frame==s.last_frame&&live_nodes==s.live_nodes&&node_request_bytes==s.node_request_bytes&&covered==s.covered&&bound==s.bound&&overflow==s.overflow&&has_last==s.has_last&&
      reserved_nodes==s.reserved_nodes&&untyped_nodes==s.untyped_nodes&&
      producer.Same(s.producer)&&producer_declarations==s.producer_declarations&&last_producer_valid==s.last_producer_valid;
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
  ColumnRecordBirthProducer producer;
  uint64_t producer_declarations{};
  uint64_t epoch{1},revision{1},last_frame{};
  uint64_t reserved_nodes{};
  bool overflow{},has_last{},last_producer_valid{},untyped_nodes{};
  void Advance(uint64_t &v) noexcept {if(v==UINT64_MAX)overflow=true;else ++v;}
  void Declare(const ColumnRecordBirthInput &input,const ColumnRecordBirthProducer &origin) noexcept
  {
    const auto current=clock.lock();
    const auto now=frame&&current?*frame:0;
    last_producer_valid=current&&origin.Matches(world,clock,now,*current,revision,input.column);
    producer=origin;
    if(last_producer_valid)Advance(producer_declarations);
    Advance(revision);last=input;has_last=true;last_frame=frame&&!clock.expired()?*frame:0;
    const auto i=static_cast<unsigned>(input.api);
    if(i>=declarations.size()){overflow=true;return;}
    Advance(declarations[i]);
  }
  void Cleared() noexcept
  {
    reserved_nodes=0;untyped_nodes=false;
    Advance(epoch);Advance(revision);declarations={};last={};has_last=false;last_frame=0;
    producer={};producer_declarations=0;last_producer_valid=false;
    overflow=epoch==UINT64_MAX||revision==UINT64_MAX;
  }
  void ReleaseNode() noexcept
  {
    if(!reserved_nodes)overflow=true;
    else --reserved_nodes;
  }
};
}
