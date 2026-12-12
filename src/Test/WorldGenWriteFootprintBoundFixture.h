#pragma once
#include "World/Chunks/GenerationColumnWriteSource.h"
#include <nlohmann/json.hpp>
#include <set>
#include <vector>
#include <cmath>

namespace cutum
{
inline nlohmann::json RunWorldGenWriteFootprintBound()
{
  using Json=nlohmann::json;using Extent=WorldGenWriteExtent;
  Json out={{"schema","worldgen-write-footprint-bound.v1"},{"status","FAIL"},
    {"cases",Json::array()},{"K02_complete",false},{"M06_complete",false}};
  const auto require=[](bool v,const char *why){if(!v)throw std::runtime_error(why);};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  try
  {
    static_assert(CHUNK_SIZE==16);static_assert(sizeof(Extent)==32);
    struct Axis{int lo,hi;uint64_t sample,aligned;};std::vector<Axis> axes;
    for(int lo=-18;lo<=0;++lo)for(int hi=0;hi<=18;++hi)
    {
      uint64_t maximum=0;
      for(int phase=0;phase<16;++phase)
      {
        std::set<int> columns;
        for(int p=lo;p<=hi;++p)columns.insert(static_cast<int>(std::floor(double(p+phase)/16.0)));
        maximum=(std::max)(maximum,uint64_t(columns.size()));
      }
      std::set<int> aligned;for(int p=lo;p<=15+hi;++p)aligned.insert(static_cast<int>(std::floor(double(p)/16.0)));
      axes.push_back({lo,hi,maximum,uint64_t(aligned.size())});
    }
    size_t pairs=0;
    for(const auto &x:axes)for(const auto &z:axes)
    {
      const Extent e{x.lo,x.hi,z.lo,z.hi};
      require(e.CheckedMaxSampleColumns()==x.sample*z.sample&&e.CheckedAlignedChunkColumns()==x.aligned*z.aligned&&
        e.MaxSampleColumns()==x.sample*z.sample&&e.AlignedChunkColumns()==x.aligned*z.aligned,"independent enumerated signed footprint oracle");++pairs;
    }
    pass("W01",{{"axis_extents",axes.size()},{"alignment_phases",16},{"extent_pairs",pairs},{"legacy_supported_results_preserved",true}});
    const auto minimum=(std::numeric_limits<int64_t>::min)(),maximum=(std::numeric_limits<int64_t>::max)();
    const auto limit=(std::numeric_limits<uint64_t>::max)();
    const Extent axis{minimum,maximum,0,0},negative{minimum,0,0,0},positive{0,maximum,0,0},both{minimum,maximum,minimum,maximum};
    require(axis.CheckedMaxSampleColumns()==(uint64_t{1}<<60)+1&&axis.CheckedAlignedChunkColumns()==(uint64_t{1}<<60)+1&&
      negative.CheckedMaxSampleColumns()==(uint64_t{1}<<59)+1&&negative.CheckedAlignedChunkColumns()==(uint64_t{1}<<59)+1&&
      positive.CheckedMaxSampleColumns()==(uint64_t{1}<<59)+1&&positive.CheckedAlignedChunkColumns()==(uint64_t{1}<<59)+1&&
      !both.CheckedMaxSampleColumns()&&!both.CheckedAlignedChunkColumns(),"full signed distances,magnitudes and checked two-axis overflow");
    const uint64_t width=(uint64_t{1}<<32)-1,height=(uint64_t{1}<<32)+1;
    const Extent exact{0,static_cast<int64_t>((width-1)*16),0,static_cast<int64_t>((height-1)*16)},
      above{0,static_cast<int64_t>((width-1)*16),0,static_cast<int64_t>(height*16)};
    require(exact.CheckedMaxSampleColumns()==limit&&exact.CheckedAlignedChunkColumns()==limit&&exact.MaxSampleColumns()==limit&&exact.AlignedChunkColumns()==limit&&
      !above.CheckedMaxSampleColumns()&&!above.CheckedAlignedChunkColumns(),"exact UINT64_MAX product versus above-limit product");
    pass("W02",{{"full_signed_axis_upper",(uint64_t{1}<<60)+1},{"negative_magnitude_upper",(uint64_t{1}<<59)+1},
      {"exact_product",limit},{"above_product_rejected",true},{"two_full_axes_rejected",true}});
    size_t rejected=0,throws=0;
    for(const auto e:std::array<Extent,6>{both,above,Extent{1,2,-1,1},Extent{-2,-1,-1,1},Extent{-1,1,1,2},Extent{2,1,0,0}})
    {
      require(!e.CheckedMaxSampleColumns()&&!e.CheckedAlignedChunkColumns(),"unsupported extent stays unknown");++rejected;
      try{(void)e.MaxSampleColumns();}catch(const std::overflow_error &){++throws;}
      try{(void)e.AlignedChunkColumns();}catch(const std::overflow_error &){++throws;}
    }
    require(throws==12&&!GenerationColumnWriteSource::From({0,0,0},axis).Supported()&&!GenerationColumnWriteSource::From({0,0,0},exact).Supported(),
      "numeric cardinality does not qualify an unaddressable physical write");
    pass("W03",{{"unsupported_extents",rejected},{"strict_legacy_exceptions",throws},{"unaddressable_generation_still_rejected",true}});
    bool stable=true;size_t allocations=SIZE_MAX;
    {observation::Scope refuse(0);for(int i=0;i<8;++i)
      stable&=Extent{-18,18,-18,18}.CheckedMaxSampleColumns()==16&&Extent{-18,18,-18,18}.CheckedAlignedChunkColumns()==25&&
        exact.CheckedMaxSampleColumns()==limit&&!above.CheckedAlignedChunkColumns()&&!both.CheckedMaxSampleColumns();
      allocations=observation::Snapshot().attempts;}
    require(stable&&allocations==0,"passive valid/unknown footprint reads allocate0");
    pass("W04",{{"queries",8},{"query_allocations",allocations},{"extent_bytes",sizeof(Extent)},{"new_data_fields",0}});
    out["status"]="PASS_CHECKED_WORLDGEN_FOOTPRINT_TERRAIN_CLOSURE_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
