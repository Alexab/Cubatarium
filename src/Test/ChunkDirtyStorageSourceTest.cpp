#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Test/OrdinaryNewObservation.h"
#include "Render/Mesh/ChunkDirtySet.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
using namespace cutum;
using Json=nlohmann::json;
using Cell=ChunkDirtyStorageCell;
constexpr glm::ivec3 First(1,2,3),Remesh(4,5,6),Deferred(-7,8,-9);
void Require(bool value,const char *message)
{
  if(!value){observation::State.fail_after=SIZE_MAX;throw std::runtime_error(message);}
}
void Retired()
{Require(!observation::State.live&&!observation::State.blocks,"all observed Dirty requests retire");}
ChunkDirtyStorageSource Exact(const UChunkDirtySet &dirty)
{
  const auto source=dirty.GetStorageSourceSnapshot();
  Require(source.Complete()&&source.owner==&dirty&&source.heap.requested==observation::State.live,
          "actual Dirty source equals independently observed ordinary requests");
  return source;
}
void Fill(UChunkDirtySet &dirty)
{
  dirty.MarkDirtyPriority(First);dirty.MarkDirtyPriority(First);
  dirty.MarkDirty(Remesh);dirty.MarkDirty(Remesh);dirty.AdvanceScheduleFrame();
}
bool Values(const UChunkDirtySet &dirty)
{
  return dirty.GetCount()==2&&dirty.GetFirstMeshCount()==1&&dirty.GetRemeshCount()==1&&
    dirty.FirstMeshQueue()[0]==First&&dirty.RemeshQueue()[0]==Remesh&&
    dirty.Contains(First)&&dirty.Contains(Remesh)&&!dirty.Contains(Deferred)&&
    dirty.GetEnqueueAgeFrames(First)==1&&dirty.GetEnqueueAgeFrames(Remesh)==1&&
    dirty.CountWithinHorizontalRadius(First,0)==1&&dirty.CountWithinHorizontalRadius(Remesh,0)==1;
}
bool Same(const ChunkDirtyStorageSource &a,const ChunkDirtyStorageSource &b)
{
  if(a.owner!=b.owner||a.present!=b.present||a.unified_current!=b.unified_current||
     a.heap.requested!=b.heap.requested||a.heap.supported!=b.heap.supported||a.heap.overflow!=b.heap.overflow)return false;
  for(size_t i=0;i<a.Count;++i){const auto &x=a.cells[i],&y=b.cells[i];
    if(x.elements!=y.elements||x.capacity!=y.capacity||x.requested!=y.requested||x.buffer_requested!=y.buffer_requested)return false;}
  return true;
}
void NoRequestQuery(const UChunkDirtySet &dirty)
{
  const auto before=observation::State;const auto expected=dirty.GetStorageSourceSnapshot();
  observation::State.fail_after=before.attempts;
  bool same=true;for(int i=0;i<8;++i)same=same&&Same(expected,dirty.GetStorageSourceSnapshot());
  observation::State.fail_after=SIZE_MAX;
  Require(same&&before.attempts==observation::State.attempts&&before.refusals==observation::State.refusals,
          "read-only fixed metadata under persistent refusal allocates0");
}
Json Cells(const ChunkDirtyStorageSource &source)
{
  Json cells=Json::array();for(const auto &c:source.cells)cells.push_back({{"elements",c.elements},
    {"capacity",c.capacity},{"requested",c.requested},{"buffer_requested",c.buffer_requested}});
  return {{"present",source.present},{"complete",source.Complete()},{"requested",source.heap.requested},
          {"unified_current",source.unified_current},{"cells",cells}};
}
}

int main(int argc,char **argv)
{
  using namespace cutum;
  if(argc!=2||std::filesystem::exists(argv[1]))return 2;
  Json report={{"schema","chunk-dirty-storage-source-p1.v1"},{"cases",Json::array()},
    {"boundary_checks",Json::array()},{"global_cardinality_qualified",false}};
  int code=1;
  try
  {
    // The omission control removes only the production age-map source row.
    // Demand/order and the independent allocator oracle must still be valid.
    bool values{},oracle{},source{};size_t ordinary{};ChunkDirtyStorageSource boundary;
    {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);values=Values(dirty);
      ordinary=observation::State.live;oracle=ordinary>0&&observation::State.blocks>0;
      boundary=dirty.GetStorageSourceSnapshot();source=boundary.Complete()&&boundary.heap.requested==ordinary;}
    Retired();report["boundary_checks"]={values,oracle,source};report["boundary"]=Cells(boundary);
    report["boundary"]["ordinary"]=ordinary;
    Require(values&&oracle&&source,"actual age-map source boundary");
    const auto pass=[&](const char *id,Json detail){report["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};

    ChunkDirtyStorageSource empty;
    {observation::Scope epoch;UChunkDirtySet dirty;empty=Exact(dirty);
      Require(empty.heap.requested>0&&dirty.empty(),"empty includes retained default hash backing");NoRequestQuery(dirty);}
    Retired();pass("D01",{{"source",Cells(empty)},{"inline_separate",sizeof(UChunkDirtySet)}});

    ChunkDirtyStorageSource filled;
    {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);filled=Exact(dirty);
      Require(Values(dirty),"dedup/order/age/column values preserved");NoRequestQuery(dirty);}
    Retired();pass("D02",Cells(filled));

    ChunkDirtyStorageSource all;
    {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);
      Require(dirty.PrioritizeScreenRayFirstMesh(First),"existing first-mesh ray promotion");
      dirty.PrioritizeScreenRayRemesh(Remesh);dirty.PrioritizeRemesh(Deferred);dirty.PrioritizeScreenRayRemesh(Deferred);
      (void)dirty.begin();all=Exact(dirty);uint64_t populated=0;
      for(size_t i=0;i<all.Count;++i)if(all.cells[i].elements)populated|=uint64_t{1}<<i;
      Require(populated==all.All&&Values(dirty)&&dirty.IsScreenRayFirstMesh(First)&&
              dirty.IsPriorityRemesh(Remesh)&&dirty.IsScreenRayRemesh(Remesh)&&dirty.IsScreenRayRemesh(Deferred),
              "all12 actual backing cells populated by production transitions");NoRequestQuery(dirty);}
    Retired();pass("D03",Cells(all));

    ChunkDirtyStorageSource lazy,materialized,stale;
    {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);lazy=Exact(dirty);
      Require(!lazy.unified_current&&!lazy.cells[static_cast<size_t>(Cell::UnifiedQueue)].elements,"lazy queue remains unbuilt");
      NoRequestQuery(dirty);const auto begin=dirty.begin();Require(begin[0]==First&&begin[1]==Remesh,"materialized exact lane order");
      materialized=Exact(dirty);Require(materialized.unified_current&&materialized.cells[2].elements==2,"actual unified backing counted");
      dirty.MarkDirty({11,12,13});stale=Exact(dirty);
      Require(!stale.unified_current&&stale.cells[2].elements==2,"stale lazy backing remains charged");NoRequestQuery(dirty);}
    Retired();pass("D04",{{"lazy",Cells(lazy)},{"materialized",Cells(materialized)},{"stale",Cells(stale)}});

    Json histories=Json::array();
    for(size_t capacity:{size_t{341},size_t{342},size_t{4096}})
    {
      ChunkDirtyStorageSource before,after;
      {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);dirty.ReserveCapacity(capacity);(void)dirty.begin();before=Exact(dirty);
        const auto &v=before.cells[0];const size_t raw=v.capacity*sizeof(glm::ivec3);
        Require(v.buffer_requested==raw+(raw>=4096?39:0),"pinned large vector request surcharge");
        dirty.Clear();after=Exact(dirty);Require(dirty.empty()&&after.heap.requested>empty.heap.requested&&
          after.cells[0].capacity==before.cells[0].capacity&&after.cells[2].capacity==before.cells[2].capacity,
          "clear keeps actual reserved vector/hash backing");NoRequestQuery(dirty);}
      Retired();histories.push_back({{"reserve",capacity},{"before",Cells(before)},{"after_clear",Cells(after)}});
    }
    size_t combined{};
    {observation::Scope epoch;UChunkDirtySet original;Fill(original);original.ReserveCapacity(4096);
      UChunkDirtySet copy(original),assigned;assigned=original;
      Require(Values(copy)&&Values(assigned),"copy and assignment retain logical values");
      UChunkDirtySet moved(std::move(copy));Require(Values(moved),"move destination preserves exact values");
      const auto a=original.GetStorageSourceSnapshot(),b=copy.GetStorageSourceSnapshot(),
        c=assigned.GetStorageSourceSnapshot(),d=moved.GetStorageSourceSnapshot();
      combined=a.heap.requested+b.heap.requested+c.heap.requested+d.heap.requested;
      Require(a.Complete()&&b.Complete()&&c.Complete()&&d.Complete()&&combined==observation::State.live,
              "copy/assigned/moved/current moved-from backings sum exactly");}
    Retired();pass("D05",{{"histories",histories},{"copy_move_combined",combined}});

    size_t prefixes{};
    {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);const auto start=observation::State.attempts;
      dirty.ReserveCapacity(4096);prefixes=observation::State.attempts-start;Exact(dirty);Require(Values(dirty),"reserve baseline values");}
    Retired();Require(prefixes>0,"reserve has real ordinary requests");Json refusals=Json::array();
    for(size_t offset=0;offset<prefixes;++offset)
    {
      size_t partial{},retry{};bool refused{};
      {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);
        observation::State.fail_after=observation::State.attempts+offset;
        try{dirty.ReserveCapacity(4096);}catch(const std::bad_alloc &){refused=true;}
        observation::State.fail_after=SIZE_MAX;partial=Exact(dirty).heap.requested;
        Require(refused&&Values(dirty)&&observation::State.refusals==1,"each reserve refusal preserves accepted demand");
        NoRequestQuery(dirty);dirty.ReserveCapacity(4096);retry=Exact(dirty).heap.requested;
        Require(Values(dirty)&&retry>=partial,"same-epoch reserve retry with partial backing");}
      Retired();refusals.push_back({{"offset",offset},{"partial",partial},{"retry",retry},{"retired",true}});
    }
    pass("D06",{{"prefixes",prefixes},{"refusals",refusals}});

    {observation::Scope epoch;UChunkDirtySet dirty;Fill(dirty);dirty.ReserveCapacity(4096);Exact(dirty);NoRequestQuery(dirty);Require(Values(dirty),"metadata does not change demand");}
    Retired();pass("D07",{{"persistent_refusal_queries",8},{"query_requests",0},{"actual_omission_boundary_checked",true}});

    // These arithmetic controls complement actual object/oracle cases. They
    // are not numeric admission sources for the still-open global N.
    auto overflow=empty;overflow.heap.requested=SIZE_MAX;
    overflow.present&=~uint64_t{1};overflow.Add(Cell::FirstMeshQueue,{1,true,false},0,0,0);
    auto duplicate=empty;duplicate.Add(Cell::FirstMeshQueue,{0,true,false},0,0,0);
    auto missing=empty;missing.present&=~uint64_t{1};
    auto unsupported=empty;unsupported.heap.supported=false;
    Require(overflow.heap.overflow&&!overflow.Complete()&&!duplicate.Complete()&&!missing.Complete()&&!unsupported.Complete(),
            "overflow/duplicate/missing/unsupported cannot claim complete bytes");
    pass("D08",{{"arithmetic_controls",true},{"actual_cache_bridge","REQUIRED_SEPARATE_OWNER_REPORT"}});
    report["status"]="PASS_SCOPED_DIRTY_BACKING_REQUIRES_OWNER_BRIDGE";report["failures"]=0;code=0;
  }
  catch(const std::exception &error)
  {observation::State.fail_after=SIZE_MAX;report["status"]="FAIL";report["failures"]=1;report["exception"]=error.what();}
  std::ofstream out(argv[1],std::ios::binary);out<<report.dump(2)<<'\n';out.close();
  std::cout<<report["status"]<<'\n';return out?code:2;
}
