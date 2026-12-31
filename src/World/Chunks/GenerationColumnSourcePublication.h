#pragma once
#include "World/Chunks/GenerationColumnWriteSource.h"
#include "Diagnostics/MemoryAccounting/GenerationQueuedInputSource.h"
#include <array>
#include <atomic>
#include <memory>
#include <mutex>

namespace cutum
{
// Fixed metadata for the SAME eight retained result leases. No payload,
// settings,content,manager,callback or growing key history is owned here.
class GenerationColumnSourceBank
{
  friend struct CooperativeTerrainWorkerSourceProbe;
public:
  static constexpr size_t Capacity=8;
  struct Ticket {uint64_t serial{};uint8_t index{255};};
  struct Summary
  {
    size_t leased{},known{},preparing{},unknown{},empty{};
    uint64_t columns_sum{},columns_max{};
    bool overflow{};
    uint64_t revision{};
  };
  struct AdmittedSummary
  {
    const GenerationColumnSourceBank *owner{};
    GenerationInputEnvironment environment;
    uint64_t revision{},columns{};
    size_t leased{},planned{},finalized{};
    bool known{};
    std::optional<uint64_t> ColumnsUpper() const noexcept
    {return owner&&known&&environment.Complete()?std::optional<uint64_t>{columns}:std::nullopt;}
    bool Same(const AdmittedSummary &s) const noexcept
    {return owner==s.owner&&environment.Same(s.environment)&&revision==s.revision&&columns==s.columns&&
        leased==s.leased&&planned==s.planned&&finalized==s.finalized&&known==s.known;}
  };
  void PublishPlan(Ticket ticket,const GenerationQueuedInputSource &source)
  {
    std::lock_guard lock(Mutex);auto *s=Find(ticket);if(!s||Overflow||s->finalized)return;
    s->plan=s->trusted?source:GenerationQueuedInputSource{};Bump();
  }
  AdmittedSummary ReadAdmitted(const GenerationInputEnvironment &environment) const
  {
    std::lock_guard lock(Mutex);AdmittedSummary out;out.owner=this;out.environment=environment;out.revision=Revision;
    out.known=!Overflow&&environment.Complete()&&environment.mutable_revision==ReadWorldGenMutableInputRevision();
    const auto add=[&](uint64_t value){if(value>=UINT64_MAX-out.columns)out.known=false;else out.columns+=value;};
    for(const auto &s:Slots)if(s.live)
    {
      ++out.leased;
      if(s.state==State::Unknown){out.known=false;continue;}
      if(s.finalized)
      {
        ++out.finalized;if(s.state==State::Preparing){out.known=false;continue;}
        if(s.state==State::Known)add(s.columns);
      }
      else
      {
        ++out.planned;if(!s.plan.Current(environment)){out.known=false;continue;}
        add(s.plan.write.columns_upper);
        // A declared actual output and its planned envelope may overlap.
        // Checked sum is conservative even if they differ after a retry.
        if(s.state==State::Known)add(s.columns);
      }
    }
    out.known=out.known&&environment.mutable_revision==ReadWorldGenMutableInputRevision();
    return out;
  }
  bool IsAdmittedCurrent(const AdmittedSummary &source,const GenerationInputEnvironment &environment) const
  {return source.ColumnsUpper()&&source.Same(ReadAdmitted(environment));}
  std::optional<Ticket> TryAcquire(bool exact_production_type)
  {
    std::lock_guard lock(Mutex);
    if(Overflow || Revision==UINT64_MAX){Overflow=true;return std::nullopt;}
    for(size_t i=0;i<Capacity;++i)if(!Slots[i].live)
    {
      auto &slot=Slots[i];if(slot.serial==UINT64_MAX){Overflow=true;Bump();return std::nullopt;}
      ++slot.serial;slot.live=true;slot.trusted=exact_production_type;slot.columns=0;slot.plan={};slot.finalized=false;
      slot.state=exact_production_type?State::Preparing:State::Unknown;Bump();
      return Ticket{slot.serial,static_cast<uint8_t>(i)};
    }
    return std::nullopt; // Physical pressure is not protocol corruption.
  }
  Ticket Acquire(bool exact_production_type)
  {
    std::lock_guard lock(Mutex);
    for(size_t i=0;i<Capacity;++i)if(!Slots[i].live)
    {
      auto &slot=Slots[i];
      if(slot.serial==UINT64_MAX)Overflow=true;else ++slot.serial;
      slot.live=true;slot.trusted=exact_production_type;slot.columns=0;slot.plan={};slot.finalized=false;
      slot.state=exact_production_type?State::Preparing:State::Unknown;
      Bump();
      return {slot.serial,static_cast<uint8_t>(i)};
    }
    Overflow=true;Bump();return {};
  }
  void Release(Ticket ticket)
  {
    std::lock_guard lock(Mutex);if(auto *s=Find(ticket)){s->live=false;s->columns=0;s->state=State::Unknown;s->plan={};s->finalized=false;Bump();}
  }
  void Publish(Ticket ticket,const GenerationColumnWriteSource &source,bool returned=false)
  {
    std::lock_guard lock(Mutex);auto *s=Find(ticket);if(!s||Overflow)return;
    // Unknown outer populators cannot publish a temporary inner result as
    // their own final output. The scheduler checks their actual return value.
    if(!returned&&!s->trusted)return;
    s->state=source.Supported()?State::Known:State::Unknown;
    s->columns=source.Supported()?source.columns_upper:0;
    if(returned){s->plan={};s->finalized=true;}
    Bump();
  }
  void Unknown(Ticket ticket)
  {
    std::lock_guard lock(Mutex);if(auto *s=Find(ticket)){s->state=State::Unknown;s->columns=0;Bump();}
  }
  void ReturnedNoStorage(Ticket ticket)
  {
    std::lock_guard lock(Mutex);if(auto *s=Find(ticket)){s->state=State::Empty;s->columns=0;s->plan={};s->finalized=true;Bump();}
  }
  Summary Read() const
  {
    std::lock_guard lock(Mutex);Summary out;out.overflow=Overflow;out.revision=Revision;
    for(const auto &s:Slots)if(s.live)
    {
      ++out.leased;
      if(s.state==State::Unknown){++out.unknown;continue;}
      if(s.state==State::Preparing){++out.preparing;continue;}
      if(s.state==State::Empty){++out.empty;continue;}
      ++out.known;out.columns_max=std::max(out.columns_max,s.columns);
      if(s.columns>UINT64_MAX-out.columns_sum)out.overflow=true;else out.columns_sum+=s.columns;
    }
    return out;
  }
  bool IsPublished(Ticket ticket,const GenerationColumnWriteSource &source) const
  {
    std::lock_guard lock(Mutex);
    if(Overflow||!source.Supported()||ticket.index>=Capacity)return false;
    const auto &slot=Slots[ticket.index];
    return slot.live&&slot.serial==ticket.serial&&slot.state==State::Known&&slot.columns==source.columns_upper;
  }
private:
  enum class State:uint8_t {Preparing,Known,Unknown,Empty};
  struct Slot {uint64_t serial{},columns{};State state{State::Unknown};bool live{},trusted{},finalized{};GenerationQueuedInputSource plan;};
  Slot *Find(Ticket t) {return t.index<Capacity&&Slots[t.index].live&&Slots[t.index].serial==t.serial?&Slots[t.index]:nullptr;}
  void Bump() {if(Revision==UINT64_MAX)Overflow=true;else ++Revision;}
  mutable std::mutex Mutex;std::array<Slot,Capacity> Slots{};bool Overflow{};uint64_t Revision{};
};

struct GenerationResultSourceOwner
{
  std::atomic<size_t> count{0};
  GenerationColumnSourceBank bank;
};

// Cooperative result-family loan. The request, result and all buffer copies
// share this one physical credit. No world, input catalog or payload is owned.
class GenerationColumnSourceLease
{
public:
  const std::shared_ptr<GenerationResultSourceOwner> owner;
  const GenerationColumnSourceBank::Ticket ticket;
  GenerationColumnSourceLease(std::shared_ptr<GenerationResultSourceOwner> root,GenerationColumnSourceBank::Ticket id)
    :owner(std::move(root)),ticket(id){}
  ~GenerationColumnSourceLease(){owner->bank.Release(ticket);}
  static std::shared_ptr<GenerationColumnSourceLease> TryCreate(const std::shared_ptr<GenerationResultSourceOwner> &root,bool trusted)
  {
    const auto id=root->bank.TryAcquire(trusted);if(!id)return {};
    try{return std::make_shared<GenerationColumnSourceLease>(root,*id);}catch(...){root->bank.Release(*id);throw;}
  }
  bool Invalidated() const noexcept {return Invalid.load(std::memory_order_acquire);}
  void Unknown()
  {std::lock_guard lock(Mutex);Invalid.store(true,std::memory_order_release);owner->bank.Unknown(ticket);}
  void Publish(const GenerationColumnWriteSource &source,bool returned=false)
  {
    std::lock_guard lock(Mutex);
    if(!source.Supported())Invalid.store(true,std::memory_order_release);
    if(Invalidated()){owner->bank.Unknown(ticket);return;}
    if(!Envelope.declared)Envelope=source;
    else {
      Envelope.min_x=std::min(Envelope.min_x,source.min_x);Envelope.max_x=std::max(Envelope.max_x,source.max_x);
      Envelope.min_z=std::min(Envelope.min_z,source.min_z);Envelope.max_z=std::max(Envelope.max_z,source.max_z);
      const uint64_t width=uint64_t(int64_t(Envelope.max_x)-Envelope.min_x+1),height=uint64_t(int64_t(Envelope.max_z)-Envelope.min_z+1);
      if(width>UINT64_MAX/height){Invalid.store(true,std::memory_order_release);owner->bank.Unknown(ticket);return;}
      Envelope.columns_upper=width*height;
    }
    owner->bank.Publish(ticket,Envelope,returned);
  }
  void ReturnedNoStorage()
  {
    std::lock_guard lock(Mutex);
    // Earlier attempts/copies can still own data. Never erase their declaration.
    if(Invalidated())owner->bank.Unknown(ticket);
    else if(Envelope.declared)owner->bank.Publish(ticket,Envelope,true);
    else owner->bank.ReturnedNoStorage(ticket);
  }
private:
  mutable std::mutex Mutex;GenerationColumnWriteSource Envelope;std::atomic<bool> Invalid{false};
};

struct GenerationColumnSourceObserver
{
  std::weak_ptr<GenerationResultSourceOwner> owner;
  uint64_t serial{};uint8_t index{255};bool unknown_sent{};
  bool cooperative_original{};
  std::shared_ptr<GenerationColumnSourceLease> lifetime;
  GenerationColumnSourceObserver()=default;
  GenerationColumnSourceObserver(const std::shared_ptr<GenerationResultSourceOwner> &source,GenerationColumnSourceBank::Ticket ticket)
    :owner(source),serial(ticket.serial),index(ticket.index){}
  explicit GenerationColumnSourceObserver(const std::shared_ptr<GenerationColumnSourceLease> &lease)
    :owner(lease->owner),serial(lease->ticket.serial),index(lease->ticket.index),lifetime(lease){}
  void Publish(const GenerationColumnWriteSource &source)
  {unknown_sent=!source.Supported();if(lifetime)lifetime->Publish(source);else if(auto root=owner.lock())root->bank.Publish({serial,index},source);}
  void PublishPlannedInput(const GenerationQueuedInputSource &source) const
  {if(auto root=owner.lock())root->bank.PublishPlan({serial,index},source);}
  void Unknown()
  {if(unknown_sent)return;unknown_sent=true;if(lifetime)lifetime->Unknown();else if(auto root=owner.lock())root->bank.Unknown({serial,index});}
};
}
