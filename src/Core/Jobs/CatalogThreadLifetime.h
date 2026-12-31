#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace cutum
{
// Pool slots are reserved before the first launch, including a replacement
// that is not yet a world member. They survive until join completes (TLS
// destruction included). No polling or registration on individual jobs.
struct CatalogThreadLifetime
{
  size_t callers{}, workers{};
  uint64_t epoch{};
  bool known{true};

  static CatalogThreadLifetime Read()
  {
    std::lock_guard lock(Mutex);
    return State;
  }
  static void Launch(size_t n) {Change(false,n,true);}
  static void Retire(size_t n,bool joined=true) {Change(false,n,false,joined);}

  // Enclose the entire desktop entry point. Nested scopes on the same
  // caller share its TLS. Pool workers are covered by Launch, never Caller.
  class Caller
  {
  public:
    Caller() {if (!Depth++) Change(true,1,true);}
    ~Caller() {if (!--Depth) Change(true,1,false);}
    Caller(const Caller &)=delete;
    Caller &operator=(const Caller &)=delete;
  };
  static bool Calling() {return Depth!=0;}

private:
  static inline thread_local size_t Depth{};
  static inline std::mutex Mutex;
  static CatalogThreadLifetime State;
  static void Change(bool caller,size_t n,bool add,bool joined=true)
  {
    if (!n) return;
    std::lock_guard lock(Mutex);
    auto &value=caller ? State.callers : State.workers;
    if (!joined || State.epoch==UINT64_MAX || (add ? n>SIZE_MAX-value : n>value))
    {
      State.known=false;
      return;
    }
    if (add) value+=n;
    else value-=n;
    ++State.epoch;
  }
};
inline CatalogThreadLifetime CatalogThreadLifetime::State{};
}
