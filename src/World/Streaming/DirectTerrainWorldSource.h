#pragma once
#include "World/Chunks/TerrainCreationSource.h"
#include "World/Chunks/TerrainResidencySource.h"

namespace cutum
{
class UWorld;
// Current installed/direct contribution only. Other admitted producer owners
// keep their separate sources; an unknown peer handoff is never numeric zero.
struct DirectTerrainWorldSource
{
  const void *world{},*streaming{},*manager{},*streamer{},*persistence{},*registry{},*operation{},*populator{};
  std::weak_ptr<const void> registry_lifetime;
  TerrainCreationSource creation;
  TerrainColumnAdmissionSource admission;
  uint64_t frame{},streaming_revision{},operation_revision{},ingress_epoch{},ingress_revision{};
  int entry_phase{},operation_kind{},operation_phase{};
  unsigned covered{};
  bool owned_service{},streaming_enabled{},streamer_enabled{},fill_allowed{},quiesce_finished{},scheduler_replacement{},world_retirement{};
  bool cooperative{},blocks_streaming{},has_worldgen{},peer_handoff_complete{};
  bool Complete() const noexcept
  {
    return world&&streaming&&manager&&creation.manager==manager&&creation.Complete()&&covered==127&&owned_service&&
      frame!=UINT64_MAX&&streaming_revision&&streaming_revision!=UINT64_MAX&&operation_revision!=UINT64_MAX&&
      (!registry||!registry_lifetime.expired());
  }
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return Complete()?creation.ColumnsUpper():std::nullopt;}
  bool Same(const DirectTerrainWorldSource &s) const noexcept
  {
    return world==s.world&&streaming==s.streaming&&manager==s.manager&&streamer==s.streamer&&persistence==s.persistence&&
      registry==s.registry&&operation==s.operation&&populator==s.populator&&
      !registry_lifetime.owner_before(s.registry_lifetime)&&!s.registry_lifetime.owner_before(registry_lifetime)&&
      creation.Same(s.creation)&&admission.Same(s.admission)&&frame==s.frame&&streaming_revision==s.streaming_revision&&
      operation_revision==s.operation_revision&&ingress_epoch==s.ingress_epoch&&ingress_revision==s.ingress_revision&&
      entry_phase==s.entry_phase&&operation_kind==s.operation_kind&&operation_phase==s.operation_phase&&covered==s.covered&&
      owned_service==s.owned_service&&streaming_enabled==s.streaming_enabled&&streamer_enabled==s.streamer_enabled&&
      fill_allowed==s.fill_allowed&&quiesce_finished==s.quiesce_finished&&scheduler_replacement==s.scheduler_replacement&&
      world_retirement==s.world_retirement&&cooperative==s.cooperative&&blocks_streaming==s.blocks_streaming&&
      has_worldgen==s.has_worldgen&&peer_handoff_complete==s.peer_handoff_complete;
  }
};
DirectTerrainWorldSource ReadDirectTerrainWorldSource(const UWorld &world) noexcept;
bool IsDirectTerrainWorldSourceCurrent(const UWorld &world,const DirectTerrainWorldSource &source) noexcept;
}
