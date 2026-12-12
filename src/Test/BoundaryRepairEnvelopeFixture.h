#pragma once
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <array>
#include <limits>
#include <type_traits>

namespace cutum
{
struct BoundaryRepairEnvelopeProbe
{
  using Json=nlohmann::json;
  static Json RunPricing();
  static Json RunSpatial();
  static Json RunFaceStorage();
  static void QueueFace(UChunkEmergeCoordinator &c,glm::ivec3 key)
  { c.EnqueueFaceDebtRepair(key); }
  static bool HasFace(const UChunkEmergeCoordinator &c,size_t i,glm::ivec3 key)
  { return c.PendingFaceDebtRepairs_.at(i)==key && c.PendingFaceDebtRepairSet_.count(key); }
  static void DrainFaces(UChunkEmergeCoordinator &c,UWorld &world,int count)
  { c.DrainFaceDebtRepairs(world,count); }
  static inline std::array<size_t,128> Requests{};
  static inline size_t RequestCount{};
  static void Observe(size_t bytes) noexcept
  {if(observation::State.active){if(RequestCount<Requests.size())Requests[RequestCount]=bytes;++RequestCount;}}
  static void Require(bool good,const char *message){if(!good)throw std::runtime_error(message);}
  static Json Run()
  {
    Json out={{"schema","boundary-repair-coalescing-m05.v1"},{"status","FAIL"},
      {"C03_complete",false},{"M05_complete",false},{"N14_complete",false}};
    try
    {
      constexpr int lo=std::numeric_limits<int>::min(),hi=std::numeric_limits<int>::max();
      const std::array<glm::ivec3,14> coordinates={{{0,0,0},{4194304,0,0},{-1,0,0},{-4194305,0,0},
        {0,1024,0},{0,-512,0},{0,512,0},{lo,0,hi},{hi,lo,lo},{lo,hi,lo},{0,lo,0},{0,hi,0},{2,0,0},{0,1,0}}};
      using Owner=decltype(UChunkEmergeCoordinator::SeaSeamRemeshCoalesceCols);
      static_assert(std::is_same_v<typename Owner::key_type,glm::ivec3>);
      struct Observer
      {
        Observer(){Requests={};RequestCount=0;observation::BeforeAttempt=&Observe;}
        ~Observer(){observation::BeforeAttempt=nullptr;}
      };
      std::array<size_t,128> original{};size_t attempts{},live{},peak{},hot_requests{};
      bool frame_clear=false,readmitted=false;
      {
        UChunkEmergeCoordinator coordinator;ProceduralSettings settings;
        auto &owner=coordinator.SeaSeamRemeshCoalesceCols;
        {
          observation::Scope scope;Observer observe;
          for(const auto coord:coordinates)Require(owner.insert(coord).second,"distinct XYZ must retain separate coalescing membership");
          attempts=observation::State.attempts;live=observation::State.live;peak=observation::State.peak;
          Require(attempts==RequestCount&&attempts<=original.size(),"complete observed insertion request array");original=Requests;
          for(const auto coord:coordinates)Require(!owner.insert(coord).second,"same coordinate coalesces");
          hot_requests=observation::State.attempts-attempts;
          Require(owner.size()==coordinates.size()&&hot_requests==0,"duplicate coalescing allocates0");
        }
        coordinator.BeginFrame(settings,0.0f,4);frame_clear=owner.empty();
        readmitted=owner.insert(coordinates.front()).second;
        Require(frame_clear&&readmitted,"actual BeginFrame clears only per-frame coalescing membership");
      }
      Json refusals=Json::array();
      for(size_t cutoff=0;cutoff<attempts;++cutoff)
      {
        bool denied=false,preserved=false,retry=false;size_t accepted{},denials{};
        {
          UChunkEmergeCoordinator coordinator;auto &owner=coordinator.SeaSeamRemeshCoalesceCols;
          {
            observation::Scope scope(cutoff);
            try{for(const auto coord:coordinates){owner.insert(coord);++accepted;}}
            catch(const std::bad_alloc &){denied=true;}
            preserved=owner.size()==accepted;
            for(size_t i=0;i<accepted;++i)preserved=preserved&&owner.count(coordinates[i])==1;
            denials=observation::State.refusals;
            observation::State.fail_after=SIZE_MAX;
            for(const auto coord:coordinates)owner.insert(coord);
            retry=owner.size()==coordinates.size();
            for(const auto coord:coordinates)retry=retry&&owner.count(coord)==1;
          }
        }
        Require(denied&&denials==1&&preserved&&retry,"allocation refusal retains all prior XYZ and identical retry succeeds");
        refusals.push_back({{"prefix",cutoff},{"refused",denied},{"refusals",denials},{"accepted_coordinates",accepted},{"membership_preserved",preserved},{"same_input_retry",retry}});
      }
      Json sizes=Json::array(),points=Json::array();
      for(size_t i=0;i<attempts;++i)sizes.push_back(original[i]);
      for(const auto p:coordinates)points.push_back({p.x,p.y,p.z});
      out["coordinates"]=points;out["unique_coordinates"]=coordinates.size();out["request_sizes"]=sizes;
      out["original_cutoffs"]=attempts;out["refusal_results"]=refusals;out["hot_requests"]=hot_requests;
      out["incremental_membership_live_bytes"]=live;out["incremental_membership_peak_bytes"]=peak;
      out["constructor_storage_included"]=false;out["coordinator_inline_bytes"]=sizeof(UChunkEmergeCoordinator);
      out["key_payload_bytes"]=sizeof(typename Owner::key_type);out["actual_frame_clear"]=frame_clear;out["next_frame_readmitted"]=readmitted;
      out["status"]="PASS_SCOPED_M05_EXACT_COORDINATE_COALESCING_REQUIRES_SOURCE_AND_LIFECYCLE_JOINS";
    }
    catch(const std::exception &error){out["exception"]=error.what();}
    observation::BeforeAttempt=nullptr;return out;
  }
};
}
