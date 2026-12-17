#pragma once
#include "Test/ColumnRetrySampleSourceFixture.h"
#include <set>
#include <tuple>

namespace cutum
{
inline CooperativeTerrainLifecycleSourceProbe::Json
CooperativeTerrainLifecycleSourceProbe::RunRelightCaptureInputDomain(
    const std::filesystem::path &report)
{
  (void)report;
  using Domain=RelightCaptureInputDomain;
  using Coord=std::tuple<int,int,int>;
  Json out={{"schema","relight-capture-input-domain-k04-2.v1"},
    {"status","FAIL"},{"cases",Json::array()},{"K04_complete",false}};
  try
  {
    UWorld world(nullptr,nullptr); TerrainIoInstallSourceProbe::Registry(world);
    world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    size_t captures=0,queries=0,attempts=0,computed=0;
    for (int profile_id=0;profile_id<3;++profile_id)
    {
      const WorldVerticalProfile profile=profile_id==0?WorldVerticalProfile(-32,31):
        profile_id==1?WorldVerticalProfile(-31,18):WorldVerticalProfile(-48,-33);
      world.BlockWorld.SetVerticalProfile(profile);
      for (int shape=0;shape<10;++shape)
      {
        RelightJobSpec spec; spec.min_world_y=profile.MinY; spec.max_world_y=profile.MaxY;
        spec.include_skylight=shape%2==0; spec.column_center_only=shape%3==0;
        const int cy=profile.MinChunkY(CHUNK_SIZE);
        if (shape<5) spec.block_positions={{-1,profile.MinY,17},{32,profile.MaxY,-17}};
        if (shape==1) spec.block_positions.push_back(spec.block_positions.front());
        if (shape==2 || shape==5 || shape==6)
        {
          spec.min_world_y=profile.MinY; spec.max_world_y=profile.MinY;
          spec.known_air_output_sections={{4,profile.MaxChunkY(CHUNK_SIZE),-5},{4,profile.MaxChunkY(CHUNK_SIZE),-5}};
          spec.light_sample_output_sections={{-4,profile.MaxChunkY(CHUNK_SIZE),5},{100,cy-1,100}};
        }
        if (shape==4) { spec.min_world_y=profile.MinY-100; spec.max_world_y=profile.MaxY+100; }
        if (shape==7) spec.max_world_y=spec.min_world_y-1;
        if (shape==8) { spec.min_world_y=profile.MaxY+1; spec.max_world_y=profile.MaxY+16; }
        std::vector<glm::ivec3> sections={{-2,cy,3},{-2,cy,3},{3,profile.MaxChunkY(CHUNK_SIZE),-4},{0,cy-1,0}};
        const auto *explicit_input=shape==3 || shape==9?&sections:nullptr;
        if (explicit_input)
        {
          // Deliberately irrelevant normal inputs cannot change explicit mode.
          spec.block_positions={{INT_MAX,0,INT_MIN}};
          spec.known_air_output_sections={{INT_MAX,cy,0}};
          spec.light_sample_output_sections={{INT_MIN,cy,0}};
          spec.include_known_air_outputs=true;
        }
        const auto before=RetrySampleFixtureViews::Shape(spec);
        const auto section_before=sections;
        const auto domain=Domain::Read(profile,spec,explicit_input);
        Require(domain.known,"actual supported immutable input has an envelope");
        // Independent, coordinate-based oracle. This enumeration exists only
        // in the fixture; the production envelope uses input cardinalities.
        std::set<Coord> targets,halo,reads;
        const int low=std::max(profile.MinY,spec.min_world_y),high=std::min(profile.MaxY,spec.max_world_y);
        if (low<=high)
        {
          if (explicit_input)
          {
            for (auto c:sections)
              if (c.y>=FloorDiv(low,CHUNK_SIZE)&&c.y<=FloorDiv(high,CHUNK_SIZE))
                targets.emplace(c.x,c.y,c.z);
          }
          else
          {
            for (auto pos:spec.block_positions)
            {
              const auto c=UChunkManager::WorldToChunk(pos);
              const int radius=spec.column_center_only?0:1;
              for(int x=c.x-radius;x<=c.x+radius;++x)
                for(int z=c.z-radius;z<=c.z+radius;++z)
                  for(int y=FloorDiv(low,CHUNK_SIZE);y<=FloorDiv(high,CHUNK_SIZE);++y)
                    targets.emplace(x,y,z);
            }
            for(auto c:spec.known_air_output_sections)
              if(profile.SliceBounds(c.y,CHUNK_SIZE)&&!world.BlockWorld.GetChunkManager().HasChunk(c)) targets.emplace(c.x,c.y,c.z);
            for(auto c:spec.light_sample_output_sections)
              if(profile.SliceBounds(c.y,CHUNK_SIZE)) targets.emplace(c.x,c.y,c.z);
          }
        }
        for(auto [x,y,z]:targets)
          for(int dx=-1;dx<=1;++dx) for(int dz=-1;dz<=1;++dz) for(int dy=-1;dy<=1;++dy)
            if(profile.SliceBounds(y+dy,CHUNK_SIZE)) halo.emplace(x+dx,y+dy,z+dz);
        reads=halo;
        if(spec.include_skylight)
          for(auto [x,y,z]:halo)
            for(int sy=y;sy<=profile.MaxChunkY(CHUNK_SIZE);++sy) reads.emplace(x,sy,z);
        auto captured=explicit_input?UChunkRelightSnapshot::CaptureSections(world.BlockWorld,spec,sections):
          UChunkRelightSnapshot::Capture(world.BlockWorld,spec);
        const auto actual=captured.InspectCaptureDomain();
        Require(actual.targets==targets.size()&&actual.immediate_reads==halo.size()&&
          actual.immediate_reads+actual.sky_reads==reads.size(),"actual capture matches independent coordinate oracle");
        Require(actual.targets<=domain.targets&&actual.immediate_reads<=domain.immediate_reads&&
          reads.size()<=domain.all_reads,"actual capture stays within pre-input bounds");
        bool same=true;size_t observed=SIZE_MAX;
        { observation::Scope refuse(0);
          for(int i=0;i<8;++i)
          {
            const auto v=Domain::Read(profile,spec,explicit_input);
            const auto &cached=captured.GetAdmittedInputDomain();
            same&=v.known&&cached.known&&v.TargetsUpper()==cached.TargetsUpper()&&
              v.ReadsUpper()==cached.ReadsUpper()&&v.columns==cached.columns&&
              v.positions==cached.positions&&v.air==cached.air&&v.samples==cached.samples&&
              v.explicit_sections==cached.explicit_sections&&v.explicit_mode==cached.explicit_mode&&
              v.immediate_reads==cached.immediate_reads;
          }
          observed=observation::Snapshot().attempts;
        }
        Require(same&&!observed&&RetrySampleFixtureViews::Shape(spec)==before&&sections==section_before,
          "eight source/cached queries allocate0 and preserve immutable inputs");
        if(shape==5)
        {
          const auto result=captured.Compute(*world.BlockRegistry);
          Require(result.inputs_complete&&!result.chunks.empty()&&result.chunks.size()<=domain.targets,
            "real CPU compute has complete inputs and bounded additional outputs");
          computed+=result.chunks.size();
        }
        if(shape==6) Require(spec.block_positions.empty()&&actual.targets>0,
          "empty position vector still captures explicit AIR/sample targets outside band");
        out["cases"].push_back({{"profile",profile_id},{"shape",shape},
          {"actual",{actual.targets,actual.immediate_reads,actual.sky_reads}},
          {"upper",{domain.targets,domain.immediate_reads,domain.all_reads}},
          {"query_attempts",observed}});
        ++captures; queries+=8;attempts+=observed;
      }
    }
    RelightJobSpec edge;edge.block_positions={{INT_MAX,0,0}};
    Require(!Domain::Read(WorldVerticalProfile(),edge).known,"unsupported block halo remains unknown");
    edge.block_positions.clear();edge.light_sample_output_sections={{INT_MIN,0,0}};
    Require(!Domain::Read(WorldVerticalProfile(),edge).known,"unsupported explicit target remains unknown");
    Require(!Domain::Read(WorldVerticalProfile(1,0),edge).known,"invalid profile remains unknown");
    std::vector<glm::ivec3> edge_sections={{INT_MAX,0,0}};
    Require(!Domain::Read(WorldVerticalProfile(),edge,&edge_sections).known,"unsupported CaptureSections halo remains unknown");
    Require(!UChunkRelightSnapshot().GetAdmittedInputDomain().known,"uncaptured default snapshot is unknown");
    Require(!Domain::FromCounts(UINT64_MAX,0,0,0,false,false,true,1,1).known&&
      !Domain::FromCounts(UINT64_MAX/9,0,0,0,false,false,true,1,1).known&&
      !Domain::FromCounts(1,UINT64_MAX-2,3,0,false,true,true,1,1).known&&
      !Domain::FromCounts(1,0,0,0,false,true,true,2,UINT64_MAX-1).known&&
      !Domain::FromCounts(0,0,0,UINT64_MAX-1,true,true,false,1,1).known,
      "sentinel and checked sum/halo/vertical overflow remain unknown");
    auto moved=UChunkRelightSnapshot::Capture(world.BlockWorld,RelightJobSpec{});
    auto copy=moved;auto successor=std::move(moved);
    Require(copy.GetAdmittedInputDomain().known&&successor.GetAdmittedInputDomain().known&&
      copy.GetAdmittedInputDomain().TargetsUpper()==successor.GetAdmittedInputDomain().TargetsUpper(),
      "immutable envelope survives snapshot copy and move");
    out["status"]="PASS";out["captures"]=captures;out["query_pairs"]=queries;
    out["query_attempts"]=attempts;out["computed_output_sections"]=computed;
    out["negative_controls"]=10;
    out["layout"]={{"descriptor",sizeof(Domain)},{"snapshot",sizeof(UChunkRelightSnapshot)}};
  }
  catch(const std::exception &e){out["exception"]=e.what();}
  return out;
}
} // namespace cutum
