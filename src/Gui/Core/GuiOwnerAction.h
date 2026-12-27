#pragma once

namespace cutum
{
// The function pointer cannot capture additional storage. The owner is
// borrowed from the screen, form or composite widget holding the control.
template<class Owner, class... Args>
struct GuiOwnerAction
{
  Owner *owner;
  void (*invoke)(Owner *, Args...);
  void operator()(Args... args) const { invoke(owner, args...); }
};

template<class Owner, class... Args>
GuiOwnerAction(Owner *, void (*)(Owner *, Args...)) -> GuiOwnerAction<Owner, Args...>;

template<class Owner, class Result, class... Args>
struct GuiOwnerQuery
{
  Owner *owner;
  Result (*invoke)(Owner *, Args...);
  Result operator()(Args... args) const { return invoke(owner, args...); }
};

template<class Owner, class Result, class... Args>
GuiOwnerQuery(Owner *, Result (*)(Owner *, Args...)) -> GuiOwnerQuery<Owner, Result, Args...>;
}
