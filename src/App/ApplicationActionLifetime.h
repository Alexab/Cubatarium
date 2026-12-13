#pragma once
#include "App/ApplicationOperationStorage.h"
#include "Core/Memory/MemberCallbackStorage.h"
#include <optional>

namespace cutum
{
// UI-thread dispatch moves the target out of its slot before invocation.
// The callback may replace its own screen. Pack identities refer to the
// moved target, never the source slot.
class ExecutingApplicationAction
{
  struct Frame
  {
    const Frame *previous;
    const UApplication *application;
    size_t bytes;
    bool known;
    ActionPackIdentity packs;
    static inline thread_local uint64_t revision{1};
    static inline thread_local const Frame *top{};
    Frame(const UApplication &app,const ApplicationActionStorage &source) noexcept
        :previous(top),application(&app),bytes(source.Total()),
         known(source.Supported() && source.callback.present) { top=this; if (revision) ++revision; }
    ~Frame() { top=previous; if (revision) ++revision; }
  };
  Frame frame;
  std::function<void()> action;
public:
  ExecutingApplicationAction(std::function<void()> &slot,const UApplication &app) noexcept
      :frame(app,InspectApplicationAction(slot,&app,true)),action(std::move(slot))
  {
    slot=nullptr;
    const auto moved=InspectApplicationAction(action,&app,true);
    frame.known=frame.known && moved.Supported() && frame.bytes==moved.Total();
    frame.packs=moved.packs;
  }
  ExecutingApplicationAction(const ExecutingApplicationAction &)=delete;
  ExecutingApplicationAction &operator=(const ExecutingApplicationAction &)=delete;
  void Invoke() { action(); }
  struct PackSources
  {
    std::array<ActionPackIdentity,3> stored{};
    std::array<uintptr_t,3> targets{};
    std::array<size_t,3> bytes{};
    uintptr_t application{};
    uint64_t revision{};
    size_t executing{};
    bool operator==(const PackSources &s) const noexcept
    {
      return stored==s.stored && targets==s.targets && bytes==s.bytes &&
          application==s.application && revision==s.revision && executing==s.executing;
    }
    bool Covered(size_t callbacks) const noexcept
    {
      if (!Current() || !application) return false;
      for (auto n:bytes)
      {
        if (n>callbacks) return false;
        callbacks-=n;
      }
      return executing<=callbacks;
    }
    bool Current() const noexcept { return revision && revision==Frame::revision; }
    template<class Predicate> bool Contains(Predicate match) const noexcept
    {
      for (const auto &id:stored) if (id.selection && match(id)) return true;
      for (auto *p=Frame::top;p;p=p->previous)
        if (p->packs.selection && match(p->packs)) return true;
      return false;
    }
    bool Selection(const void *p) const noexcept
    { return Contains([&](auto &id){ return id.selection==reinterpret_cast<uintptr_t>(p); }); }
    bool Ids(const void *p) const noexcept
    {
      const auto address=reinterpret_cast<uintptr_t>(p);
      return Contains([&](auto &id){return id.primary==address || id.secondary==address;});
    }
    bool Text(const void *p) const noexcept
    { return Contains([&](auto &id){ return id.owner==reinterpret_cast<uintptr_t>(p); }); }
  };
  static std::optional<PackSources> Packs(const UApplication &app,const ApplicationOperationStorage &ops) noexcept
  {
    const auto active=Read(app);
    if (!active || !Frame::revision || !ops.supported || ops.overflow ||
        ops.application!=reinterpret_cast<uintptr_t>(&app) || ops.thread!=std::this_thread::get_id() ||
        !ops.epoch || !ops.runner.supported) return {};
    PackSources out;
    out.application=ops.application;
    out.revision=Frame::revision;
    out.executing=active->executing;
    const auto add=[&](size_t i,const ActionPackIdentity &id,bool required) {
      if (!required) return id==ActionPackIdentity{};
      if (!id.Complete() || out.Selection(reinterpret_cast<const void *>(id.selection))) return false;
      out.stored[i]=id;
      return true;
    };
    for (size_t i=0;i<ops.actions.size();++i)
    {
      const auto &a=ops.actions[i];
      if (!a.Supported() || !add(i,a.packs,a.kind==ApplicationActionKind::CreateWorld)) return {};
      out.targets[i]=a.target;
      out.bytes[i]=a.Total();
    }
    if (!add(2,ops.runner.packs,ops.runner.present)) return {};
    out.targets[2]=ops.runner.object;
    out.bytes[2]=ops.runner.Total();
    return out;
  }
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
void DispatchApplicationAction(std::function<void()> &slot,UApplication &app);
}
