#pragma once
#include "App/ApplicationActionLifetime.h"
#include "World/Core/WorldOwnedStorage.h"

namespace cutum
{
// Borrowed identities at a synchronous launcher boundary. Never hold a
// callable or invoke a target to discover what it owns.
struct CatalogCallbackOwners
{
  std::array<CallbackStorageSnapshot,MemberCallbackCells+10> cells{};
  ApplicationWidgetCallbacks widgets;
  ExecutingApplicationAction::Storage actions;
  uintptr_t world{},generator{},gui{},screen{};
  size_t memberBytes{},generatorBytes{},worldBytes{},total{};

  bool Capture(const MemberCallbackStorageSnapshot &members,const WorldOwnedStorageSnapshot &owned,
               const ApplicationWidgetCallbacks &ui,const ExecutingApplicationAction::Storage &active,
               const void *context,const void *attached)
  {
    if (!members.Supported(MemberCallbackAll) || !members.world || members.world!=owned.world ||
        !owned.supported || owned.overflow || !owned.borrowed_context_matches ||
        !ui.supported || !ui.context || !context || ui.attached!=bool(attached) ||
        ui.checked!=(1u<<ApplicationWidgetCallbacks::Count)-1) return false;
    world=members.world;
    generator=owned.generation.pipeline;
    gui=reinterpret_cast<uintptr_t>(context);
    screen=reinterpret_cast<uintptr_t>(attached);
    widgets=ui;
    actions=active;
    memberBytes=members.Requested();
    generatorBytes=owned.generation.requests[static_cast<size_t>(PipelineStorageCell::Callbacks)];
    if (memberBytes==SIZE_MAX || active.wrappers>memberBytes ||
        owned.callbacks[0].requests>generatorBytes) return false;
    worldBytes=0;
    for (size_t i=0;i<cells.size();++i)
    {
      const auto &c=i<MemberCallbackCells ? members.rows[i] : owned.callbacks[i-MemberCallbackCells];
      if (!c.supported || (!c.cell && (c.present || c.requests))) return false;
      if (c.cell)
        for (size_t j=0;j<i;++j) if (c.cell==cells[j].cell) return false;
      cells[i]=c;
      // The first world row is OnColumnMeshDirty in the generator context.
      if (i>MemberCallbackCells)
      {
        if (c.requests>SIZE_MAX-worldBytes) return false;
        worldBytes+=c.requests;
      }
    }
    total=memberBytes;
    for (auto part:{active.additional,ui.total,generatorBytes,worldBytes})
    {
      if (part>SIZE_MAX-total) return false;
      total+=part;
    }
    return true;
  }
  bool Same(const CatalogCallbackOwners &b) const
  {
    if (world!=b.world || generator!=b.generator || gui!=b.gui || screen!=b.screen ||
        memberBytes!=b.memberBytes || generatorBytes!=b.generatorBytes ||
        worldBytes!=b.worldBytes || total!=b.total) return false;
    for (size_t i=0;i<cells.size();++i)
    {
      const auto &x=cells[i], &y=b.cells[i];
      if (x.cell!=y.cell || x.owner!=y.owner || x.present!=y.present || x.supported!=y.supported ||
          x.requests!=y.requests || x.capture_inline!=y.capture_inline) return false;
    }
    const auto &u=b.widgets;
    const auto &a=b.actions;
    return widgets.supported && u.supported && widgets.bytes==u.bytes && widgets.total==u.total &&
        widgets.checked==u.checked && widgets.present==u.present && widgets.context==u.context &&
        widgets.attached==u.attached && widgets.menuActions==u.menuActions &&
        widgets.progressActions==u.progressActions && widgets.hudActions==u.hudActions &&
        widgets.windowActions==u.windowActions && actions.depth==a.depth &&
        actions.executing==a.executing && actions.wrappers==a.wrappers &&
        actions.captured==a.captured && actions.runner==a.runner && actions.additional==a.additional;
  }
};
}
