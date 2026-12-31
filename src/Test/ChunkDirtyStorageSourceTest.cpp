#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Test/OrdinaryNewObservation.h"
#include "Render/Mesh/ChunkDirtyIngress.h"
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

using Domain = ChunkDirtyStorageDomain;
void Covers(const UChunkDirtySet &dirty, const Domain &limit)
{
  const auto actual = dirty.GetStorageSourceSnapshot();
  Require(actual.Complete() && limit.owner == &dirty && actual.heap.requested <= limit.retained,
          "interval owner and total");
  for (size_t i = 0; i < Domain::Count; ++i)
  {
    const auto &a = actual.cells[i], &b = limit.cells[i];
    Require(a.elements <= b.elements && a.capacity <= b.capacity &&
            a.requested <= b.requested && a.buffer_requested <= b.buffer_requested,
            "interval cell limit");
  }
}

Json Interval(size_t reserve)
{
  Domain limit;
  ChunkDirtyStorageSource before, first, remesh, cleared;
  size_t peak{};
  {
    observation::Scope epoch;
    UChunkDirtySet dirty;
    dirty.PrioritizeScreenRayRemesh(Deferred);
    before = Exact(dirty);
    const auto attempts = observation::State.attempts;
    limit = Domain::Read(dirty, 257, reserve).value();
    Require(limit.coordinates == 259 && !Domain::Read(dirty, std::nullopt, reserve) &&
            !Domain::Read(dirty, 1, std::nullopt) && !Domain::Read(dirty, SIZE_MAX, 0) &&
            !Domain::Read(dirty, INT_MAX, 0) && !Domain::Read(dirty, 0, size_t{INT_MAX}+1) &&
            observation::State.attempts == attempts && Same(before, Exact(dirty)),
            "pins, unsupported inputs and passive interval read");
    const auto check = [&] {
      Exact(dirty);
      Covers(dirty, limit);
      Require(observation::State.peak <= limit.transient, "interval ordinary peak");
    };
    dirty.ReserveCapacity(reserve);
    check();
    const auto key = [](int i) { return glm::ivec3{i-126, i%13-6, -i}; };
    for (int i=0; i<257; ++i)
    {
      dirty.MarkDirtyPriority(key(i));
      Require(dirty.PrioritizeScreenRayFirstMesh(key(i)), "signed first-mesh priority");
      check();
    }
    (void)dirty.begin();
    first = Exact(dirty);
    Require(first.cells[0].elements == 257 && (reserve != 256 || first.cells[3].capacity == 2048),
            "forced bucket growth at 257");
    check();
    for (int i=0; i<257; ++i)
    {
      dirty.MarkDirty(key(i), true);
      dirty.PrioritizeScreenRayRemesh(key(i));
      check();
    }
    (void)dirty.begin();
    remesh = Exact(dirty);
    Require(remesh.cells[1].elements == 257, "remesh transfer");
    dirty.Erase(key(0));
    check();
    dirty.Clear();
    check();
    cleared = Exact(dirty);
    const auto retained = Domain::Read(dirty, 0, 0).value();
    Require(retained.coordinates == 0 && retained.retained == cleared.heap.requested,
            "empty predecessor still prices retained buffers");
    Covers(dirty, retained);
    dirty.MarkDirty(Deferred);
    check();
    peak = observation::State.peak;
  }
  Retired();
  Json caps = Json::array();
  for (const auto &c : limit.cells)
    caps.push_back({c.elements, c.capacity, c.buffer_requested, c.requested});
  return {{"reserve",reserve},{"additional",257},{"coordinates",limit.coordinates},
          {"retained",limit.retained},{"transient",limit.transient},{"peak",peak},
          {"limits",caps},{"before",Cells(before)},{"first",Cells(first)},
          {"remesh",Cells(remesh)},{"cleared",Cells(cleared)}};
}
// Sweep actual ordinary-new attempts. A retry runs on the same owner without
// a second producer or a reset of the pending queue.
Json MaintenanceRefusals()
{
  Json evidence = Json::object();
  for (const std::string mode : {"ray","deferred","ordinary","promotion","stage","after","consume"})
  {
    size_t requests = 0;
    for (size_t offset = 0; offset <= requests; ++offset)
    {
      {
        observation::Scope epoch;
        UChunkDirtySet dirty;
        Fill(dirty);
        PendingRemeshAfterApply after;
        uint64_t rank = 0;
        after.Insert(First, rank);
        if (mode == "consume")
        {
          dirty.PrioritizeScreenRayRemesh(Remesh);
          dirty.ClearDeferredScreenRayRemesh(Remesh);
          (void)dirty.begin();
        }
        auto apply = [&] {
          if (mode == "ray") dirty.PrioritizeScreenRayRemesh(Remesh);
          if (mode == "deferred") dirty.PrioritizeScreenRayRemesh(Deferred);
          if (mode == "ordinary") dirty.MarkDirty(Deferred);
          if (mode == "promotion") dirty.MarkDirtyPriority(Remesh);
          if (mode == "stage")
          {
            UChunkDirtySet staged(dirty);
            staged.MarkDirtyPriority(Deferred);
            dirty = std::move(staged);
          }
          if (mode == "after") after.Insert(Deferred, rank);
          if (mode == "consume") dirty.RemoveAt(dirty.begin()+1);
        };
        bool refused = false;
        const size_t start = observation::State.attempts;
        if (offset)
          observation::State.fail_after = start + offset - 1;
        try { apply(); } catch (const std::bad_alloc &) { refused = true; }
        observation::State.fail_after = SIZE_MAX;
        if (!offset)
        {
          requests = observation::State.attempts - start;
          Require(requests && !refused, "real admission requests");
        }
        else
        {
          Require(refused && Values(dirty), "old lane order and age retained");
          Require(after.size() == 1 && after.Head() == First, "old after owner retained");
          Require(dirty.IsPriorityRemesh(Remesh) == (mode == "consume") &&
                  dirty.IsScreenRayRemesh(Remesh) == (mode == "consume") &&
                  !dirty.IsScreenRayRemesh(Deferred), "partial ray flags after refusal");
          apply();
        }
        if (mode == "after")
          Require(after.size() == 2 && after.Head() == First, "RAA successor");
        if (mode == "promotion")
          Require(dirty.IsFirstMesh(Remesh) && dirty.FirstMeshQueue().front() == Remesh, "promotion retry");
        if (mode == "ordinary" || mode == "stage")
          Require(dirty.Contains(Deferred) && dirty.GetCount() == 3, "new owner retry");
        if (mode == "ray")
          Require(dirty.IsScreenRayRemesh(Remesh) && dirty.IsPriorityRemesh(Remesh), "ray retry");
        if (mode == "deferred" || mode == "consume")
        {
          const auto key = mode == "consume" ? Remesh : Deferred;
          dirty.MarkDirty(key);
          Require(dirty.IsScreenRayRemesh(key) && dirty.IsPriorityRemesh(key), "successor retry");
        }
        UChunkDirtySet::OrderingWindow window;
        const auto before = observation::State.attempts;
        const auto candidates = dirty.ReadOrderingWindow(window);
        Require(before == observation::State.attempts && candidates == dirty.GetCount() &&
                window[0] == First && window[1] == Remesh, "allocation-free ordering after retry");
        glm::ivec3 current{};
        Require(dirty.NextMaintenanceCoord(current) && current == First, "oldest survives");
        Require(dirty.NextMaintenanceCoord(current) && current == Remesh, "second survives");
      }
      Retired();
    }
    evidence[mode] = requests;
  }
  return evidence;
}

}

int main(int argc,char **argv)
{
  using namespace cutum;
  if(argc>2||(argc==2&&std::filesystem::exists(argv[1])))return 2;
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
      for (const auto *owner : {&original,&assigned,&moved})
        Covers(*owner, Domain::Read(*owner,0,0).value());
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
        const auto limit = Domain::Read(dirty,0,4096).value();
        observation::State.fail_after=observation::State.attempts+offset;
        try{dirty.ReserveCapacity(4096);}catch(const std::bad_alloc &){refused=true;}
        observation::State.fail_after=SIZE_MAX;partial=Exact(dirty).heap.requested;Covers(dirty,limit);
        Require(refused&&Values(dirty)&&observation::State.refusals==1,"each reserve refusal preserves accepted demand");
        NoRequestQuery(dirty);dirty.ReserveCapacity(4096);retry=Exact(dirty).heap.requested;
        Covers(dirty,limit);Require(observation::State.peak<=limit.transient&&Values(dirty)&&retry>=partial,"same-epoch reserve retry with partial backing");}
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
    for (int reserve : {0,256,320,341,342,4096})
      report["intervals"].push_back(Interval(reserve));
    using Ingress = ChunkDirtyIngress;
    std::array<size_t,Ingress::Count> entries{};
    {
      observation::Scope epoch;
      UChunkDirtySet dirty,foreign;
      const Ingress::Region region{Deferred,Deferred.y,Deferred.y,false};
      const auto attempts=observation::State.attempts;
      Ingress::Witness watch(region,Domain::Read(dirty,region.Size(),0));
      Require(observation::State.attempts==attempts,"passive region");
      {
        Ingress::Scope scope(watch);
        dirty.PrioritizeRemesh(Deferred);
        dirty.PrioritizeScreenRayRemesh(Deferred);
        Require(dirty.empty()&&dirty.IsScreenRayRemesh(Deferred),"absent pin before ticket");
        dirty.MarkDirty(Deferred);
        dirty.MarkDirtyPriority(Deferred);
        dirty.PrioritizeScreenRayFirstMesh(Deferred);
        dirty.MarkDirty(Deferred,true);
      }
      entries=watch.calls;
      Require(watch.valid&&entries==std::array<size_t,5>{2,1,1,1,1},"five ingress lanes");
      Ingress::Witness wrong(region,watch.limit),outside(region,watch.limit),missing(region,std::nullopt);
      { Ingress::Scope scope(wrong); foreign.MarkDirty(Deferred); }
      { Ingress::Scope scope(outside); dirty.MarkDirty(First); }
      Require(!wrong.valid&&!outside.valid&&!missing.valid,"foreign, outside and missing controls");
    }
    Retired();
    report["ingress"]=entries;
    report["maintenance_refusals"]=MaintenanceRefusals();
    report["status"]="PASS_SCOPED_DIRTY_BACKING_REQUIRES_OWNER_BRIDGE";report["failures"]=0;code=0;
  }
  catch(const std::exception &error)
  {observation::State.fail_after=SIZE_MAX;report["status"]="FAIL";report["failures"]=1;report["exception"]=error.what();}
  // CTest runs without a report path. Keep file output for evidence runs.
  if(argc==1)
  {
    std::cout<<report.dump(2)<<'\n';
    return std::cout?code:2;
  }
  std::ofstream out(argv[1],std::ios::binary);out<<report.dump(2)<<'\n';out.close();
  std::cout<<report["status"]<<'\n';return out?code:2;
}
