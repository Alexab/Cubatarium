#pragma once
#include "WorldGen/Core/CatalogMemberProjection.h"
#include "Core/Memory/MemberCallbackStorage.h"

namespace cutum
{
// One owning desktop world at a stable launcher boundary. Stored callback
// cells are inspected without invocation. Queued and external callbacks and
// earlier catalog versions are separate obligations.
struct CatalogResourceProjection
{
  using Family=CatalogInputFamily;
  std::array<size_t,4> bytes{};
  uint64_t supplied{};
  size_t distinctBytes{},callbackCells{},callbackBytes{},present{};
  bool sharedBase{},callbacksKnown{},closedRejected{};
  uint64_t callbackMask{};

  template<class Core,class App,class Launcher>
  static std::optional<CatalogResourceProjection> Read(const Core &core,const App &app,
      const Launcher &launcher,const CatalogMemberProjection &members)
  {
    const auto start=CatalogBuildLifetime::Read();
    if (!start.Idle() || start.revision!=members.loaderRevision ||
        members.threads.domain.worlds!=1 || !launcher.world || !launcher.geometry ||
        !launcher.bases || !launcher.cubes || !launcher.objects) return std::nullopt;
    const auto same=[](const auto &a,const auto &b) {
      return a && a.get()==b.get() && !a.owner_before(b) && !b.owner_before(a);
    };
    if (!same(core.GetObjectLibrary(),launcher.objects) ||
        !same(core.GetTextureCubeStorage(),launcher.cubes)) return std::nullopt;
    const auto merge=core.GetBlockMergeRegistry();
    if (!merge) return std::nullopt;
    const auto sources=[&] {
      return std::array<CatalogInputVersionSource,4>{
        ReadBlockMergeInputFamily(merge),ReadPrefabLibraryInputFamily(launcher.objects),
        ReadCpuTextureInputFamily(launcher.bases),ReadGpuPublicationInputFamily(launcher.cubes)};
    };
    const auto initial=sources();
    CatalogResourceProjection out;
    out.sharedBase=initial[3].HasPeer(initial[2]);
    if (initial[3].SharesIdentity(initial[2])!=out.sharedBase) return std::nullopt;
    const auto *world=launcher.world.get();
    const auto *geometry=launcher.geometry->GetWorldForStorage()==world ? launcher.geometry.get() : nullptr;
    AllocatorSourcePhase phase(NewRootStorageEpoch(),1);
    const auto callbacks=world->InspectStoredMemberCallbacks(geometry,&app,phase,true);
    phase.Close();
    out.closedRejected=!world->InspectStoredMemberCallbacks(geometry,&app,phase,true).Supported(MemberCallbackAll);
    out.callbackMask=callbacks.provided;
    out.callbacksKnown=callbacks.Supported(MemberCallbackAll);
    out.callbackBytes=callbacks.Requested();
    if (out.callbackBytes==SIZE_MAX) return std::nullopt;
    for (size_t i=0;i<callbacks.rows.size();++i)
    {
      const auto &row=callbacks.rows[i];
      if (!row.cell && (row.present || row.requests)) return std::nullopt;
      if (row.cell)
      {
        for (size_t j=0;j<i;++j) if (row.cell==callbacks.rows[j].cell) return std::nullopt;
        ++out.callbackCells;
      }
      out.present+=row.present;
    }
    const auto final=sources();
    constexpr Family expected[]={Family::BlockMerge,Family::PrefabLibrary,Family::CpuTexture,Family::GpuPublication};
    for (size_t i=0;i<initial.size();++i)
    {
      const auto &s=initial[i];
      if (s.InputFamily()!=expected[i] || !s.SameObjects(final[i]) ||
          !s.SameControl(final[i]) || !(s.Stamp()==final[i].Stamp())) return std::nullopt;
      const auto body=s.Current();
      if (body.overflow) return std::nullopt;
      if (!body.supported) continue;
      out.supplied|=uint64_t{1}<<static_cast<size_t>(expected[i]);
      out.bytes[i]=body.requested_heap_upper;
      // GPU publication includes the base payload and its factory.
      if (i==2 && out.sharedBase) continue;
      if (out.bytes[i]>SIZE_MAX-out.distinctBytes) return std::nullopt;
      out.distinctBytes+=out.bytes[i];
    }
    if (out.sharedBase && !out.bytes[3]) out.distinctBytes=0;
    const auto threads=CatalogThreadLifetime::Read();
    if (!threads.known || members.threads.epoch!=threads.epoch || !start.Current()) return std::nullopt;
    return out;
  }
};
}
