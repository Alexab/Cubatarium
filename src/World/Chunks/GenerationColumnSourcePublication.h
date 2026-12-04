#pragma once
#include "World/Chunks/GenerationColumnWriteSource.h"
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
public:
  static constexpr size_t Capacity=8;
  struct Ticket {uint64_t serial{};uint8_t index{255};};
  struct Summary
  {
    size_t leased{},known{},preparing{},unknown{},empty{};
    uint64_t columns_sum{},columns_max{};
    bool overflow{};
  };
  Ticket Acquire(bool exact_production_type)
  {
    std::lock_guard lock(Mutex);
    for(size_t i=0;i<Capacity;++i)if(!Slots[i].live)
    {
      auto &slot=Slots[i];
      if(slot.serial==UINT64_MAX)Overflow=true;else ++slot.serial;
      slot.live=true;slot.trusted=exact_production_type;slot.columns=0;
      slot.state=exact_production_type?State::Preparing:State::Unknown;
      return {slot.serial,static_cast<uint8_t>(i)};
    }
    Overflow=true;return {};
  }
  void Release(Ticket ticket)
  {
    std::lock_guard lock(Mutex);if(auto *s=Find(ticket)){s->live=false;s->columns=0;s->state=State::Unknown;}
  }
  void Publish(Ticket ticket,const GenerationColumnWriteSource &source,bool returned=false)
  {
    std::lock_guard lock(Mutex);auto *s=Find(ticket);if(!s||Overflow)return;
    // Unknown outer populators cannot publish a temporary inner result as
    // their own final output. The scheduler checks their actual return value.
    if(!returned&&!s->trusted)return;
    s->state=source.Supported()?State::Known:State::Unknown;
    s->columns=source.Supported()?source.columns_upper:0;
  }
  void Unknown(Ticket ticket)
  {
    std::lock_guard lock(Mutex);if(auto *s=Find(ticket)){s->state=State::Unknown;s->columns=0;}
  }
  void ReturnedNoStorage(Ticket ticket)
  {
    std::lock_guard lock(Mutex);if(auto *s=Find(ticket)){s->state=State::Empty;s->columns=0;}
  }
  Summary Read() const
  {
    std::lock_guard lock(Mutex);Summary out;out.overflow=Overflow;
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
private:
  enum class State:uint8_t {Preparing,Known,Unknown,Empty};
  struct Slot {uint64_t serial{},columns{};State state{State::Unknown};bool live{},trusted{};};
  Slot *Find(Ticket t) {return t.index<Capacity&&Slots[t.index].live&&Slots[t.index].serial==t.serial?&Slots[t.index]:nullptr;}
  mutable std::mutex Mutex;std::array<Slot,Capacity> Slots{};bool Overflow{};
};

struct GenerationResultSourceOwner
{
  std::atomic<size_t> count{0};
  GenerationColumnSourceBank bank;
};

struct GenerationColumnSourceObserver
{
  std::weak_ptr<GenerationResultSourceOwner> owner;
  uint64_t serial{};uint8_t index{255};bool unknown_sent{};
  GenerationColumnSourceObserver()=default;
  GenerationColumnSourceObserver(const std::shared_ptr<GenerationResultSourceOwner> &source,GenerationColumnSourceBank::Ticket ticket)
    :owner(source),serial(ticket.serial),index(ticket.index){}
  void Publish(const GenerationColumnWriteSource &source)
  {unknown_sent=!source.Supported();if(auto root=owner.lock())root->bank.Publish({serial,index},source);}
  void Unknown()
  {if(unknown_sent)return;unknown_sent=true;if(auto root=owner.lock())root->bank.Unknown({serial,index});}
};
}
