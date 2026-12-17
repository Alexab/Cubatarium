#pragma once
#include "Core/Memory/RootStorageSource.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/GenerationColumnWriteSource.h"
#include "World/Core/CooperativeTerrainBounds.h"

namespace cutum
{
// Producer declarations since the last real consumer transition. N0 is
// captured BEFORE publishing that transition, never by a diagnostic getter.
struct TerrainIngressSource
{
  const void *owner{},*manager{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t epoch{},revision{},predecessor_revision{},predecessor_columns{};
  TerrainColumnRectangle installed;
  RequiredDataLease required;
  unsigned covered{};
  bool entry{},known{true};
  bool Complete() const noexcept
  {return owner&&manager&&!clock.expired()&&epoch&&revision&&covered==15&&known&&bool(installed.CheckedCount());}
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    const auto count=*installed.CheckedCount();
    if(count>UINT64_MAX-predecessor_columns)return std::nullopt;
    return predecessor_columns+count;
  }
  bool Same(const TerrainIngressSource &s) const noexcept
  {
    return owner==s.owner&&manager==s.manager&&!clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&
      epoch==s.epoch&&revision==s.revision&&predecessor_revision==s.predecessor_revision&&predecessor_columns==s.predecessor_columns&&
      installed.min_x==s.installed.min_x&&installed.max_x==s.installed.max_x&&installed.min_z==s.installed.min_z&&installed.max_z==s.installed.max_z&&
      required.center==s.required.center&&required.radius==s.required.radius&&entry==s.entry&&covered==s.covered&&known==s.known;
  }
};

class TerrainIngressState
{
  friend struct CooperativeTerrainHandoffSourceProbe;
public:
  void BeginTransition(const void *owner,const UChunkManager &manager,RequiredDataLease required,bool entry) noexcept
  {
    const auto identity=manager.GetInputRevisionIdentity();
    const bool same_clock=!State.clock.owner_before(identity)&&!identity.owner_before(State.clock);
    if(State.epoch&&same_clock&&State.owner==owner&&State.manager==&manager&&State.required.center==required.center&&
       State.required.radius==required.radius&&State.entry==entry)return;
    if(!State.epoch)State.epoch=NewRootStorageEpoch();
    Bump();
    const auto prior=manager.GetTerrainResidencySourceSnapshot();
    State.owner=owner;State.manager=&manager;State.clock=identity;
    State.predecessor_revision=prior.revision;
    State.predecessor_columns=prior.Get(TerrainResidencyCell::TerrainColumns);
    State.known=State.known&&State.epoch&&prior.Complete();
    State.installed={};State.required=required;State.entry=entry;
    if(required.radius>=0&&!Addressable({int64_t(required.center.x)-required.radius,int64_t(required.center.x)+required.radius,
      int64_t(required.center.z)-required.radius,int64_t(required.center.z)+required.radius}))State.known=false;
  }
  void Publish(const UChunkManager &manager,const std::optional<TerrainColumnRectangle> &rectangle) noexcept
  {
    Bump();
    const auto identity=manager.GetInputRevisionIdentity();
    if(!State.epoch||State.manager!=&manager||State.clock.owner_before(identity)||identity.owner_before(State.clock)||
       !rectangle||!rectangle->CheckedCount()||!*rectangle->CheckedCount()||!Addressable(*rectangle))
    {State.known=false;return;}
    const auto prior=State.installed.CheckedCount();
    if(!prior){State.known=false;return;}
    if(!*prior)State.installed=*rectangle;
    else {
      State.installed.min_x=std::min(State.installed.min_x,rectangle->min_x);State.installed.max_x=std::max(State.installed.max_x,rectangle->max_x);
      State.installed.min_z=std::min(State.installed.min_z,rectangle->min_z);State.installed.max_z=std::max(State.installed.max_z,rectangle->max_z);
      if(!State.installed.CheckedCount())State.known=false;
    }
  }
  void Publish(const UChunkManager &manager,const GenerationColumnWriteSource &source) noexcept
  {
    Publish(manager,source.Supported()?std::optional<TerrainColumnRectangle>{{source.min_x,source.max_x,source.min_z,source.max_z}}:std::nullopt);
  }
  TerrainIngressSource Read(const UChunkManager &manager) const noexcept
  {
    TerrainIngressSource out;out.owner=State.owner;out.manager=State.manager;out.clock=State.clock;
    out.epoch=State.epoch;out.revision=State.revision;out.known=State.known;out.covered|=1;
    out.predecessor_columns=State.predecessor_columns;out.predecessor_revision=State.predecessor_revision;out.covered|=2; // Actual pretransition terrain predecessor source.
    out.installed=State.installed;out.covered|=4;
    out.required=State.required;out.entry=State.entry;out.covered|=8;
    const auto identity=manager.GetInputRevisionIdentity();
    if(out.manager!=&manager||out.clock.owner_before(identity)||identity.owner_before(out.clock))out.known=false;
    return out;
  }
private:
  static bool Addressable(const TerrainColumnRectangle &r) noexcept
  {
    const auto x0=TerrainColumnRectangle::CheckedChunkOrigin(r.min_x),x1=TerrainColumnRectangle::CheckedChunkOrigin(r.max_x),
      z0=TerrainColumnRectangle::CheckedChunkOrigin(r.min_z),z1=TerrainColumnRectangle::CheckedChunkOrigin(r.max_z);
    return x0&&x1&&z0&&z1&&bool(TerrainColumnRectangle::ExpandedBlocks(*x0,*x1,*z0,*z1,{},true));
  }
  void Bump() noexcept {if(State.revision==UINT64_MAX)State.known=false;else ++State.revision;}
  TerrainIngressSource State;
};
}
