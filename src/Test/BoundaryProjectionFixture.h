#pragma once
#include "World/Streaming/BoundaryProjection.h"

namespace cutum
{
struct BoundaryProjectionProbe
{
  using P = BoundaryProjection;
  using Json = nlohmann::json;
  static Json Values(const P::Bounds &b)
  {
    return Json::array({b.columns,b.sections,b.visits,b.dependency,b.stale_light});
  }
  static Json Describe(const P::Frame &f)
  {
    return {{"epoch",f.stamp.epoch},{"target",f.stamp.target_id},{"peer",f.stamp.peer_id},
      {"target_light",f.stamp.target_light},{"peer_coverage",f.stamp.peer_coverage},
      {"retained",Values(f.retained)},{"drain",Values(f.drain)},
      {"approach",Values(f.approach)},{"callbacks",Values(f.callbacks)},
      {"total",Values(f.Total().value())}};
  }
  template<class World>
  static auto Capture(World &world, glm::ivec3 target)
  {
    const auto initial=P::Read(world,target,0,target,8).value();
    const auto read=[&](P::Stamp s){return P::Read(world,target,0,target,8,&s).has_value();};
    auto changed=initial.stamp;
    if(!read(changed))throw std::runtime_error("current boundary input");
    ++changed.target_light;
    if(read(changed))throw std::runtime_error("stale light");
    changed=initial.stamp;++changed.peer_coverage;
    if(read(changed))throw std::runtime_error("stale coverage");
    changed=initial.stamp;++changed.attempted_light;
    if(read(changed))throw std::runtime_error("stale overlay attempt");
    return initial;
  }
  template<class World>
  static Json Transition(World &world,glm::ivec3 target,const P::Frame &before,
                         const P::Frame &absent)
  {
    const auto now=Capture(world,target);
    if(P::Read(world,target,0,target,8,&before.stamp)||
       P::Read(world,target,0,target,8,&absent.stamp))
      throw std::runtime_error("stale boundary generation");
    auto total=P::Join(P::Join(before.Total(),absent.Total()),now.Total());
    total=P::Join(total,P::Removal(target.y,target.y));
    return {{"before",Describe(before)},{"absent",Describe(absent)},{"restored",Describe(now)},
            {"overlap",Values(total.value())},{"rejected_stale",true}};
  }
};
}
