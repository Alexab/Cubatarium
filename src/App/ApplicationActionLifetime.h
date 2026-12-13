#pragma once
#include "App/ApplicationOperationStorage.h"
#include "Core/Memory/MemberCallbackStorage.h"
#include <optional>

namespace cutum
{
class UGuiContext;
// UI-thread dispatch moves the target out of its slot before invocation.
// Only retain its measured size. The callback may replace its own screen.
class ExecutingApplicationAction
{
  struct Frame
  {
    const Frame *previous;
    const UApplication *application;
    size_t bytes;
    bool known;
    static inline thread_local const Frame *top{};
    Frame(const UApplication &app,const ApplicationActionStorage &source) noexcept
        :previous(top),application(&app),bytes(source.Total()),
         known(source.Supported() && source.callback.present) { top=this; }
    ~Frame() { top=previous; }
  };
  Frame frame;
  std::function<void()> action;
public:
  ExecutingApplicationAction(std::function<void()> &slot,const UApplication &app,
      const UNewWorldScreen *create,const ULoadWorldScreen *load) noexcept
      :frame(app,InspectApplicationAction(slot,&app,create,load,true)),action(std::move(slot))
  { slot=nullptr; }
  ExecutingApplicationAction(const ExecutingApplicationAction &)=delete;
  ExecutingApplicationAction &operator=(const ExecutingApplicationAction &)=delete;
  void Invoke() { action(); }
  struct Storage
  {
    size_t depth{},executing{},wrappers{},captured{},runner{},additional{};
  };
  static std::optional<Storage> Read(const UApplication &app) noexcept
  {
    Storage out;
    for (auto *p=Frame::top;p;p=p->previous)
    {
      if (!p->known || p->application!=&app || p->bytes>SIZE_MAX-out.executing) return {};
      ++out.depth;
      out.executing+=p->bytes;
    }
    return out;
  }
  static std::optional<Storage> Join(const UApplication &app,const AllocatorSourcePhase &phase,
      const ApplicationOperationStorage &operations,const MemberCallbackStorageSnapshot &members) noexcept
  {
    auto out=Read(app);
    if (!out || !operations.supported || operations.overflow || !phase.IsOpen() || !phase.epoch ||
        phase.participants!=1 || operations.epoch!=phase.epoch || operations.thread!=std::this_thread::get_id() ||
        operations.application!=reinterpret_cast<uintptr_t>(&app) || members.overflow || members.conflict) return {};
    constexpr MemberCallbackCell slots[]={MemberCallbackCell::PendingAction,MemberCallbackCell::OperationComplete};
    for (size_t i=0;i<operations.actions.size();++i)
    {
      const size_t index=static_cast<size_t>(slots[i]);
      const auto &a=operations.actions[i];
      const auto &m=members.rows[index];
      if (!(members.provided&(uint64_t{1}<<index)) || !m.supported || !a.Supported() ||
          !m.cell || m.cell!=a.callback.cell || m.owner!=a.callback.owner ||
          m.present!=a.callback.present || m.requests!=a.callback.requests ||
          m.capture_inline!=a.callback.capture_inline || a.Captured()>SIZE_MAX-out->captured) return {};
      out->captured+=a.Captured();
    }
    out->wrappers=operations.Wrappers();
    out->runner=operations.runner.Total();
    if (out->runner>SIZE_MAX-out->captured || out->executing>SIZE_MAX-out->runner-out->captured) return {};
    // Both stored function implementations are already in the member rows.
    out->additional=out->executing+out->runner+out->captured;
    return out;
  }
};
void DispatchApplicationAction(std::function<void()> &slot,UApplication &app,const UGuiContext *gui);
}
