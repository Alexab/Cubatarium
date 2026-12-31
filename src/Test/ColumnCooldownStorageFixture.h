#pragma once
#include "Test/OrdinaryNewObservation.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnFlowRecordDomain.h"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{
struct ColumnCooldownStorageProbe
{
  using Flow = UColumnFlowExecutor;
  using Json = nlohmann::json;

  static void Require(bool ok, const char *why)
  {
    if (!ok) throw std::runtime_error(why);
  }

  static Json Run()
  {
    Json out={{"status","FAIL"}};
    try
    {
      const auto key=Flow::MakeCooldownKey({-57,21},ColumnWorkKind::RelightThenMesh);
      for (bool retry : {false,true})
      {
        for (bool renew : {false,true})
        {
          size_t refusals=0;
          for (size_t cut=0;cut<=8;++cut)
          {
            Flow flow;
            auto &index=retry?flow.relight_retry_after_frame_:flow.last_dispatch_frame_;
            auto &receipts=retry?flow.retry_expiry_:flow.dispatch_expiry_;
            const auto arm=[&]{
              if (retry) flow.SetRelightRetryCooldown(key);
              else flow.SetDispatchCooldown(key);
            };
            flow.frame_counter_=UINT32_MAX-1;
            if (renew) arm();
            const auto previous=renew?index.at(key):0;
            flow.AdvanceCooldownFrame();
            bool failed=false;
            {
              observation::Scope stop(cut);
              try { arm(); } catch (const std::bad_alloc &) { failed=true; }
            }
            if (failed)
            {
              ++refusals;
              Require(index.size()==size_t(renew)&&receipts.size()==size_t(renew)&&
                      (!renew||(index.at(key)==previous&&receipts.front().second==previous)),
                      "partial cooldown survived refusal");
              // Let the old deadline run out without a repair enqueue.
              flow.AdvanceCooldownFrame();
              Require(index.size()==size_t(renew),"early expiry after refusal");
              flow.AdvanceCooldownFrame();
              Require(index.empty()&&receipts.empty(),"stale key after refusal");
              arm();
            }
            Require(index.size()==1&&receipts.back().second==index.at(key),"missing receipt");
            for (int age=1;age<=3;++age)
            {
              flow.AdvanceCooldownFrame();
              Require(index.size()==size_t(age<3),"renewal expiry age");
            }
            Require(receipts.empty(),"expired receipt");
            if (!failed) break;
          }
          Require(refusals>0&&refusals<8,"missing allocation refusal or success");
          out["cuts"].push_back({{"retry",retry},{"renew",renew},{"refusals",refusals}});
        }
      }

      constexpr auto probes=ColumnFlowRecordDomain::ProbeBudget(INT_MAX);
      static_assert(probes==16&&Flow::kEnqueueCooldownFrames==3);
      Flow flow;
      bool ok=true;
      observation::Counts pressure{},cleared{};
      {
        observation::Scope observe;
        for (int frame=0;frame<96;++frame)
        {
          flow.AdvanceCooldownFrame();
          for (int i=0;i<probes;++i)
          {
            const auto k=Flow::MakeCooldownKey({frame,-i},ColumnWorkKind::RelightThenMesh);
            flow.SetDispatchCooldown(k);
            flow.SetRelightRetryCooldown(k);
          }
          const size_t count=std::min(frame+1,3)*probes;
          ok&=flow.last_dispatch_frame_.size()==count&&flow.dispatch_expiry_.size()==count&&
              flow.relight_retry_after_frame_.size()==count&&flow.retry_expiry_.size()==count;
        }
        pressure=observation::Snapshot();
        flow.Clear();
        cleared=observation::Snapshot();
      }
      Require(ok&&flow.last_dispatch_frame_.empty()&&flow.dispatch_expiry_.empty()&&
              flow.relight_retry_after_frame_.empty()&&flow.retry_expiry_.empty(),"pressure or clear");
      out["pressure"]={{"frames",96},{"per_frame",probes},{"per_lane",48},
        {"live_growth",pressure.live},{"peak_growth",pressure.peak},{"clear_growth",cleared.live},
        {"executor_inline",sizeof(Flow)},{"cleared",true}};
      out["status"]="PASS_COOLDOWN_REFUSAL_RENEWAL_AND_EXPIRY";
    }
    catch (const std::exception &error) { out["exception"]=error.what(); }
    return out;
  }
};
}
