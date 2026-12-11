#include "World/Chunks/ChunkManager.h"
#include "World/Math/GridMath.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Mesh/Contracts/MeshApplyPolicy.h"
#include "World/Streaming/SeaSeamRemeshPolicy.h"
#include "World/Streaming/RelightInstallPlanner.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/FrameStreamingBudget.h"
#include "World/Streaming/MemoryBudgetController.h"
#include "World/Streaming/RingReadinessBudget.h"
#include "World/Streaming/NearFovWorkPriority.h"
#include "World/Streaming/ColumnRecordProducerProtocol.h"

#include <glm/glm.hpp>
#include <cstdlib>
#include <iostream>
#include <unordered_set>
#include <vector>
#include <array>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace
{

using CoordSet = std::unordered_set<glm::ivec3, cutum::IVec3Hash>;

void CollectTerrainMeshDirtySeamed(glm::ivec3 ground_chunk_coord, int min_y,
                                   int max_y, bool include_horizontal_neighbors,
                                   CoordSet &out)
{
  cutum::ForEachSeamedRepairSlice(ground_chunk_coord, min_y, max_y,
                                 include_horizontal_neighbors,
                                 [&](glm::ivec3 coord) { out.insert(coord); });
}

void Expect(bool cond, const char *message)
{
  if (!cond)
  {
    std::cerr << "terrain_mesh_dirty_seam_test: " << message << std::endl;
    std::exit(1);
  }
}

int64_t OracleChunkY(int block)
{
  const int64_t value=block,width=cutum::CHUNK_SIZE;
  return value/width-(value%width<0?1:0);
}

void CheckSignedRepairDomains()
{
  constexpr int low=std::numeric_limits<int>::min(),high=std::numeric_limits<int>::max();
  const std::array<int,9> edges={low,low+1,low/cutum::CHUNK_SIZE,-1,0,1,high/cutum::CHUNK_SIZE,high-1,high};
  const std::array<std::pair<int,int>,10> bands={{{48,48},{0,80},{-17,-16},{-1,0},{0,0},{15,16},{16,31},{low,low+15},{high-15,high},{1,0}}};
  size_t horizontal_cases=0,seamed_cases=0,offset_cases=0;
  for(const int x:edges)for(const int z:edges)for(const bool halo:{false,true})
  {
    std::vector<glm::ivec3> columns,expected_columns;
    const int64_t radius=halo?1:0;
    for(int64_t cx=int64_t(x)-radius;cx<=int64_t(x)+radius;++cx)
      for(int64_t cz=int64_t(z)-radius;cz<=int64_t(z)+radius;++cz)
        if(cx>=low&&cx<=high&&cz>=low&&cz<=high)expected_columns.emplace_back(int(cx),0,int(cz));
    cutum::ForEachHorizontalRepairColumn({x,91,z},halo,[&](glm::ivec3 p){columns.push_back(p);});
    Expect(columns==expected_columns,"signed horizontal halo matches independent wide-domain enumeration and order");
    ++horizontal_cases;
    for(const auto band:bands)
    {
      std::vector<glm::ivec3> actual,expected;
      if(band.first<=band.second)
        for(const auto p:expected_columns)
          for(int64_t cy=OracleChunkY(band.first);cy<=OracleChunkY(band.second);++cy)
            expected.emplace_back(p.x,int(cy),p.z);
      cutum::ForEachSeamedRepairSlice({x,91,z},band.first,band.second,halo,[&](glm::ivec3 p){actual.push_back(p);});
      Expect(actual==expected,"signed seamed slice traversal matches independent domain including empty bands");
      ++seamed_cases;
    }
  }
  for(int x:edges)for(int y:edges)for(int z:edges)
    for(int dx=-1;dx<=1;++dx)for(int dy=-1;dy<=1;++dy)for(int dz=-1;dz<=1;++dz)
    {
      const glm::ivec3 base(x,y,z),delta(dx,dy,dz);
      const int64_t wx=int64_t(x)+dx,wy=int64_t(y)+dy,wz=int64_t(z)+dz;
      const bool representable=wx>=low&&wx<=high&&wy>=low&&wy<=high&&wz>=low&&wz<=high;
      const auto actual=cutum::OffsetChunkForRepair(base,delta);
      Expect(bool(actual)==representable,"one-step repair offset has exact representability");
      if(actual)
      {
        Expect(*actual==glm::ivec3(int(wx),int(wy),int(wz)),"repair offset never wraps to a different key");
        const auto inverse=cutum::MeshRepairNeighborOffset(base,*actual);
        Expect(bool(inverse)==(dx!=0||dy!=0||dz!=0),"halo offset excludes exactly the center");
        if(inverse)Expect(*inverse==delta,"every representable neighbor roundtrips exactly");
      }
      ++offset_cases;
    }
  for(int axis=0;axis<3;++axis)
  {
    glm::ivec3 a(0),b(0);a[axis]=low;b[axis]=high;
    Expect(!cutum::MeshRepairNeighborOffset(a,b)&&!cutum::MeshRepairNeighborOffset(b,a),"opposite signed extremes are not adjacent");
    b[axis]=low+2;Expect(!cutum::MeshRepairNeighborOffset(a,b),"distance2 is not a halo neighbor");
  }
  Expect(!cutum::OffsetChunkForRepair({high,0,0},{high,0,0}),"wide positive addition rejects unrepresentable key");
  Expect(!cutum::OffsetChunkForRepair({low,0,0},{low,0,0}),"wide negative addition rejects unrepresentable key");
  Expect(horizontal_cases==162&&seamed_cases==1620&&offset_cases==19683,"complete registered finite domain");
  std::cout<<"repair_domains horizontal="<<horizontal_cases<<" seamed="<<seamed_cases<<" offsets="<<offset_cases<<std::endl;
}

void CheckBlockBandDomains()
{
  constexpr int low=std::numeric_limits<int>::min(),high=std::numeric_limits<int>::max();
  const std::array<int,9> edges={low,low+1,low/cutum::CHUNK_SIZE,-1,0,1,high/cutum::CHUNK_SIZE,high-1,high};
  const std::array<int,6> paddings={-1,0,1,16,32,high};
  size_t lower_cases=0,upper_cases=0;
  for(int boundary:edges)for(int padding:paddings)for(int world_bound:edges)
  {
    const int64_t pad=padding>0?padding:0;
    const int64_t expanded_low=int64_t(boundary)-pad,expanded_high=int64_t(boundary)+pad;
    const int64_t expected_low=expanded_low<world_bound?world_bound:expanded_low;
    const int64_t expected_high=expanded_high>world_bound?world_bound:expanded_high;
    const int actual_low=cutum::RepairBlockBandLower(boundary,padding,world_bound);
    const int actual_high=cutum::RepairBlockBandUpper(boundary,padding,world_bound);
    Expect(actual_low==expected_low&&actual_low>=world_bound,"lower block band expands and clamps without overflow");
    Expect(actual_high==expected_high&&actual_high<=world_bound,"upper block band expands and clamps without overflow");
    ++lower_cases;++upper_cases;
  }
  Expect(cutum::RepairBlockBandLower(low,16,low)==low,"minimum block band remains minimum");
  Expect(cutum::RepairBlockBandUpper(high,32,high)==high,"maximum block band remains maximum");
  Expect(cutum::RepairBlockBandLower(63,16,-64)==47&&cutum::RepairBlockBandUpper(63,32,319)==95,"ordinary sea band unchanged");
  Expect(cutum::RepairBlockBandLower(1,0,0)>cutum::RepairBlockBandUpper(0,0,10),"inverted interval remains inverted");
  Expect(lower_cases==486&&upper_cases==486,"complete registered block-band domains");
  std::cout<<"block_band_domains lower="<<lower_cases<<" upper="<<upper_cases<<std::endl;
}

uint64_t OracleAxisDistance(int a,int b)
{
  // Bias signed32 onto its ordered unsigned domain; compare without sharing
  // the production signed subtraction/absolute-value implementation.
  const uint64_t first=uint32_t(a)^0x80000000u,second=uint32_t(b)^0x80000000u;
  return first>second?first-second:second-first;
}

void CheckRepairDistanceDomains()
{
  static_assert(sizeof(int)==4);
  static_assert(std::is_same_v<decltype(cutum::ChunkRepairAxisDistance(0,0)),int64_t>);
  static_assert(std::is_same_v<decltype(cutum::ChunkRepairHorizontalDistance({0,0},{0,0})),int64_t>);
  constexpr int low=std::numeric_limits<int>::min(),high=std::numeric_limits<int>::max();
  const std::array<int,9> edges={low,low+1,low/cutum::CHUNK_SIZE,-1,0,1,high/cutum::CHUNK_SIZE,high-1,high};
  size_t axis_cases=0,horizontal_cases=0;
  for(int a:edges)for(int b:edges)
  {
    const auto distance=cutum::ChunkRepairAxisDistance(a,b);
    Expect(distance>=0&&uint64_t(distance)==OracleAxisDistance(a,b),"wide axis distance matches ordered unsigned reference");
    ++axis_cases;
  }
  for(int ax:edges)for(int az:edges)for(int bx:edges)for(int bz:edges)
  {
    const uint64_t dx=OracleAxisDistance(ax,bx),dz=OracleAxisDistance(az,bz);
    const uint64_t expected=dx>dz?dx:dz;
    const auto distance=cutum::ChunkRepairHorizontalDistance({ax,az},{bx,bz});
    Expect(distance>=0&&uint64_t(distance)==expected,"horizontal distance stays exact through maximum signed separation");
    for(int radius:{0,1,2,4,high})
      Expect((distance<=radius)==(expected<=uint64_t(radius)),"far coordinates never alias a near repair ring");
    ++horizontal_cases;
  }
  Expect(cutum::ChunkRepairAxisDistance(low,high)==4294967295LL,"full signed distance is not narrowed or saturated");
  Expect(axis_cases==81&&horizontal_cases==6561,"complete registered direct-distance domains");
  std::cout<<"repair_distance_domains axis="<<axis_cases<<" horizontal="<<horizontal_cases<<std::endl;
}

void CheckRepairPolicyDistancePipeline()
{
  static_assert(std::is_same_v<decltype(cutum::LitApplyColumnInput{}.focus_horiz),int64_t>);
  static_assert(std::is_same_v<decltype(cutum::MeshWorkAdmissionInput{}.nearest_miss_horiz),int64_t>);
  static_assert(std::is_same_v<decltype(cutum::FrameStreamingBudgetInput{}.miss_horiz),int64_t>);
  static_assert(std::is_same_v<decltype(cutum::MemoryBudgetSample{}.miss_horiz),int64_t>);
  static_assert(std::is_same_v<decltype(cutum::RingReadinessInputs{}.miss_horiz),int64_t>);
  static_assert(std::is_same_v<decltype(&cutum::ShouldPinIsolatedMissUnderfeet),bool(*)(bool,int64_t)>);
  static_assert(std::is_same_v<decltype(&cutum::ShouldSkipSpawnMeshWhileRelightDeferred),bool(*)(bool,int64_t)>);
  const std::array<int64_t,11> distances={-1,0,1,2,3,4,5,16,2147483647LL,2147483648LL,4294967295LL};
  size_t cases=0;
  for(const int64_t distance:distances)
  {
    cutum::LitApplyColumnInput lit;lit.focus_horiz=distance;
    cutum::MeshWorkAdmissionInput admission;admission.nearest_miss_horiz=distance;
    cutum::FrameStreamingBudgetInput frame;frame.miss_horiz=distance;
    cutum::MemoryBudgetSample memory;memory.miss_horiz=distance;
    cutum::RingReadinessInputs ring;ring.miss_horiz=distance;
    Expect(lit.focus_horiz==distance&&admission.nearest_miss_horiz==distance&&frame.miss_horiz==distance&&memory.miss_horiz==distance&&ring.miss_horiz==distance,"actual policy inputs retain exact wide distance or negative unknown");
    Expect(cutum::ShouldPinIsolatedMissUnderfeet(true,distance)==(distance>=0&&distance<=2),"wide witness pin preserves actual near predicate");
    Expect(cutum::ShouldEnqueueWitnessOwnedFirstMesh(true,distance,true)==(distance>=0&&distance<=4),"wide first-mesh ownership preserves actual near predicate");
    Expect(cutum::ShouldSkipSpawnMeshWhileRelightDeferred(true,distance)==(distance<=cutum::kVisualStageLitDrawableHoriz),"wide spawn soft-defer does not narrow far values");
    Expect(cutum::ShouldMarkMissingOnceOnLitReady(true,true,0,lit.focus_horiz,true,4)==(distance>=0&&distance<=4),"MarkMissing consumes actual wide input");
    Expect(cutum::IsMissFirstMeshClass(true,5,admission.nearest_miss_horiz)==(distance>=0&&distance<=4),"admission class consumes actual wide distance");
    const int64_t expected_boost=distance<4?4-distance:0;
    Expect(cutum::ColumnFlowFirstMeshPriority(100,distance,4)==100+expected_boost,"wide priority retains original bounded result");
    Expect(cutum::ColumnFlowRelightPriorityUnderMiss(100,distance,4,true)==99,"relight priority cap unchanged");
    ++cases;
  }
  Expect(cutum::ColumnFlowFirstMeshPriority(std::numeric_limits<int>::max(),0,4)==std::numeric_limits<int>::max(),"priority result stays in actual ticket representation");
  Expect(cases==11,"all registered wide policy inputs executed");
  std::cout<<"repair_policy_distance_cases="<<cases<<std::endl;
}

void CheckRepairDistanceSourceProtocol()
{
  using Protocol=cutum::ColumnRecordProducerProtocol;
  static_assert(sizeof(Protocol)==24);
  const std::array<int64_t,11> distances={-1,0,1,2,3,4,5,16,2147483647LL,2147483648LL,4294967295LL};
  std::unordered_set<uint64_t> inputs;
  size_t compatible=0,extended=0;
  cutum::LitApplyColumnInput input;input.relit_chunks.resize(1);input.relit_chunks[0].coord={3,-4,5};
  for(const int64_t distance:distances)
  {
    Protocol legacy,current;legacy.Add(static_cast<uint32_t>(distance));current.AddFocusDistance(distance);
    const bool original=distance>=std::numeric_limits<int>::min()&&distance<=std::numeric_limits<int>::max();
    if(original){Expect(legacy.value==current.value,"original int source encoding remains exactly compatible");++compatible;}
    else{Expect(legacy.value!=current.value,"wide source input differs from its lossy original word");++extended;}
    Expect(current.items==0&&current.known,"focus encoding creates no storage count or unknown source");
    input.focus_horiz=distance;const auto protocol=Protocol::Input(input);
    Expect(protocol.items==1&&protocol.known,"actual typed Input retains real snapshot item count");
    Expect(inputs.insert(protocol.value).second,"distinct finite distances keep distinct actual Input observations");
  }
  Protocol unknown_word,far_word;unknown_word.Add(uint32_t(-1));far_word.Add(uint32_t(4294967295LL));
  Expect(unknown_word.value==far_word.value,"original source-word alias reproduced");
  input.focus_horiz=-1;const auto unknown=Protocol::Input(input);
  input.focus_horiz=4294967295LL;const auto far=Protocol::Input(input);
  Expect(unknown.value!=far.value,"actual source observation distinguishes unknown from maximum distance");
  Expect(compatible==9&&extended==2,"all registered legacy and extension source cases executed");
  std::cout<<"repair_distance_source_protocol_cases="<<distances.size()<<" compatible="<<compatible<<" extended="<<extended<<std::endl;
}

void CheckRepairFaceCoordinateDomains()
{
  constexpr int low=std::numeric_limits<int>::min(),high=std::numeric_limits<int>::max();
  const std::array<int,9> edges={low,low+1,low/cutum::CHUNK_SIZE,-1,0,1,high/cutum::CHUNK_SIZE,high-1,high};
  size_t cases=0;
  for(int x:edges)for(int y:edges)for(int z:edges)for(int face=0;face<6;++face)
  {
    const glm::ivec3 origin(x,y,z),delta=cutum::ChunkMeshFaceNeighborDelta(face);
    Expect(cutum::ChunkMeshFaceIndexForDelta(delta)==face,"actual face direction and mask index agree");
    const int64_t nx=int64_t(x)+delta.x,ny=int64_t(y)+delta.y,nz=int64_t(z)+delta.z;
    const bool representable=nx>=low&&nx<=high&&ny>=low&&ny<=high&&nz>=low&&nz<=high;
    const auto neighbor=cutum::OffsetChunkForRepair(origin,delta);
    Expect(bool(neighbor)==representable,"actual face neighbor has exact representability");
    if(neighbor)
    {
      Expect(*neighbor==glm::ivec3(int(nx),int(ny),int(nz)),"actual face neighbor never wraps coordinates");
      const auto back=cutum::OffsetChunkForRepair(*neighbor,-delta);
      Expect(back&&*back==origin,"every representable actual face returns to the original chunk");
    }
    ++cases;
  }
  Expect(cases==4374,"all registered face-coordinate combinations executed");
  std::cout<<"repair_face_coordinate_cases="<<cases<<std::endl;
}

} // namespace


void CheckSeaSeamProfileDomains()
{
  constexpr int low=std::numeric_limits<int>::min(), high=std::numeric_limits<int>::max();
  const std::array<int,9> edges={low,low+1,low/16,-1,0,1,high/16,high-1,high};
  const std::array<int,5> widths={-1,0,1,16,high};
  const std::array<std::pair<int,int>,4> profiles={{{low,high},{-64,319},{0,0},{1,0}}};
  const std::array<cutum::SeaSeamEyeContext,3> contexts={cutum::SeaSeamEyeContext::Inland,cutum::SeaSeamEyeContext::AirNearFluid,cutum::SeaSeamEyeContext::Underwater};
  size_t profile_cases=0,band_cases=0,face_cases=0;
  auto floor=[](int64_t value,int64_t width){return value/width-(value%width<0?1:0);};
  for(int sea:edges)for(int cy:edges)for(int width:widths)for(auto context:contexts)for(auto profile:profiles)
  {
    const bool valid=width>0 && profile.first<=profile.second;
    int a=19,b=19;
    const bool actual=cutum::TrySeaSeamRemeshYRangeForPublisher(sea,width,profile.second,cy,context,a,b,profile.first);
    Expect(actual==valid,"checked sea profile validity");
    int expected_count=-1;
    if(valid)
    {
      const bool underwater=context==cutum::SeaSeamEyeContext::Underwater;
      const int64_t first=underwater?int64_t(cy)*width:int64_t(sea)-width;
      const int64_t last=underwater?(int64_t(cy)+1)*width-1:int64_t(sea)+2LL*width;
      const int64_t left=std::max<int64_t>(profile.first,first),right=std::min<int64_t>(profile.second,last);
      if(left<=right)
      {
        Expect(a==left && b==right,"sea range exact wide intersection");
        expected_count=int(floor(right,width)-floor(left,width)+1);
      }
      else
      {
        Expect(a>b,"disjoint sea range stays empty, never fabricated boundary slice");
        expected_count=0;
      }
      if(context!=cutum::SeaSeamEyeContext::Underwater)
      {
        Expect(cutum::SeaSeamRemeshMinYSurface(sea,width,profile.first)==left,"surface lower helper exact");
        Expect(cutum::SeaSeamRemeshMaxYSurface(sea,width,profile.second)==right,"surface upper helper exact");
      }
    }
    else Expect(a>b,"invalid sea range inverted sentinel");
    Expect(cutum::SeaSeamRemeshChunksPerPeerColumn(sea,width,profile.second,cy,context,profile.first)==expected_count,"sea count distinguishes invalid, empty and exact slices");
    int ca=19,cb=19;
    cutum::SeaSeamRemeshYRangeForPublisher(sea,width,profile.second,cy,context,ca,cb,profile.first);
    Expect(a==ca && b==cb,"enum range compatibility wrapper");
    cutum::SeaSeamRemeshYRangeForPublisher(sea,width,profile.second,cy,context==cutum::SeaSeamEyeContext::Underwater,ca,cb,profile.first);
    Expect(a==ca && b==cb,"bool range compatibility wrapper");
    Expect(cutum::SeaSeamRemeshChunksPerPeerColumn(sea,width,profile.second,cy,context==cutum::SeaSeamEyeContext::Underwater,profile.first)==expected_count,"bool count compatibility wrapper");
    ++profile_cases;
  }
  for(int sea:edges)for(int cy:edges)for(auto context:contexts)for(int band:{-1,0,1,2,4,high-1,high})
  {
    const int64_t delta=int64_t(cy)-sea;
    const uint64_t distance=delta<0?uint64_t(-delta):uint64_t(delta);
    const bool expected=band>=0 && distance<=uint64_t(band);
    Expect(cutum::ShouldRemeshSeaSeamOnFirstDrawable(cy,sea,context,band,band)==expected,"sea signed distance and band gate");
    ++band_cases;
  }
  for(int x:edges)for(int z:edges)
  {
    const int expected=z==0 && x==-1?1:z==0 && x==1?0:x==0 && z==-1?5:x==0 && z==1?4:-1;
    Expect(cutum::SeaSeamPeerFaceTowardPublisher(x,z)==expected,"sea peer exact horizontal face or invalid delta");
    ++face_cases;
  }
  Expect(profile_cases==4860 && band_cases==1701 && face_cases==81,"sea finite domain membership");
  std::cout << "sea_profile_cases=" << profile_cases << " bands=" << band_cases << " faces=" << face_cases << std::endl;
}


void CheckRepairBlockOriginsAndTraversal()
{
  constexpr int low=std::numeric_limits<int>::min(),high=std::numeric_limits<int>::max();
  const std::array<int,13> edges={low,low+1,low/16-1,low/16,low/16+1,-1,0,1,high/16-1,high/16,high/16+1,high-1,high};
  size_t axis_cases=0,chunk_cases=0,band_cases=0,traversal_cases=0;
  auto oracle=[&](int axis)
  {
    const int64_t first=int64_t(axis)*16;
    return first>=low && first+15<=high;
  };
  for(int axis:edges)
  {
    const auto origin=cutum::RepairChunkBlockOrigin(axis);
    Expect(origin.has_value()==oracle(axis),"block origin rejects unsupported full slices");
    if(origin)
    {
      Expect(int64_t(*origin)==int64_t(axis)*16,"block origin exact before narrowing");
      Expect(int64_t(*origin)+15<=high && cutum::FloorDiv(*origin,16)==axis && cutum::FloorDiv(*origin+15,16)==axis,"full block slice exact roundtrip");
    }
    ++axis_cases;++band_cases;
  }
  for(int x:edges)for(int y:edges)for(int z:edges)
  {
    const auto origin=cutum::RepairChunkBlockOrigin(glm::ivec3(x,y,z));
    Expect(origin.has_value()==(oracle(x)&&oracle(y)&&oracle(z)),"full XYZ block origin checks every axis");
    if(origin)Expect(int64_t(origin->x)==int64_t(x)*16 && int64_t(origin->y)==int64_t(y)*16 && int64_t(origin->z)==int64_t(z)*16,"block origin exact XYZ identity");
    ++chunk_cases;
  }
  const std::array<std::pair<int,int>,12> intervals={{{low,low},{low,low+1},{low+1,low+3},{-2,2},{-1,-1},{0,0},{1,1},{high-3,high},{high,high},{1,0},{high,low},{low+1,low}}};
  for(auto interval:intervals)
  {
    std::vector<int> actual,expected;
    // Independent count/index reference; no inclusive int increment at the endpoint.
    const int64_t count=std::max<int64_t>(0,int64_t(interval.second)-interval.first+1);
    for(int64_t index=0;index<count;++index)expected.push_back(int(int64_t(interval.first)+index));
    cutum::ForEachChunkRepairSlice(interval.first,interval.second,[&](int cy){actual.push_back(cy);Expect(actual.size()<=5,"slice endpoint traversal terminates");});
    Expect(actual==expected,"inclusive slice traversal exact order and empty/endpoints");
    ++traversal_cases;
  }
  Expect(axis_cases==13 && chunk_cases==2197 && band_cases==13 && traversal_cases==12,"block origin finite membership");
  std::cout << "repair_block_origin_cases axis=" << axis_cases << " xyz=" << chunk_cases << " bands=" << band_cases << " traversal=" << traversal_cases << std::endl;
}


void CheckRepairNumericIngress()
{
  const size_t maximum=std::numeric_limits<size_t>::max();
  const size_t imax=size_t(std::numeric_limits<int>::max());
  const std::array<size_t,13> queues={0,1,2,3,4,15,16,imax-1,imax,imax+1,imax+2,maximum-1,maximum};
  const std::array<int,6> budgets={std::numeric_limits<int>::min(),-1,0,1,16,std::numeric_limits<int>::max()};
  size_t queue_cases=0,camera_cases=0;
  for(size_t queued:queues)for(int budget:budgets)
  {
    const uint64_t expected=budget<=0?0:queued<uint64_t(budget)?uint64_t(queued):uint64_t(budget);
    Expect(cutum::RepairQueueAttemptCount(queued,budget)==expected,"queue bound before narrowing keeps real available work");
    ++queue_cases;
  }
  const float low=float(std::numeric_limits<int>::min()), high=float(std::numeric_limits<int>::max());
  const std::array<float,12> positions={-std::numeric_limits<float>::infinity(),std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN(),std::nextafter(low,-std::numeric_limits<float>::infinity()),low,std::nextafter(low,0.0f),-16.5f,-0.5f,0.0f,16.5f,std::nextafter(high,0.0f),high};
  for(float position:positions)
  {
    const double cell=std::floor(double(position));
    const bool valid=std::isfinite(cell) && cell>=double(std::numeric_limits<int>::min()) && cell<=double(std::numeric_limits<int>::max());
    const auto actual=cutum::RepairChunkAxisFromPosition(position);
    Expect(actual.has_value()==valid,"camera height checked before integer conversion");
    if(actual)
    {
      const int64_t block=int64_t(cell);
      const int64_t expected=block/16-(block%16<0?1:0);
      Expect(*actual==expected,"camera slice exact signed quotient");
    }
    ++camera_cases;
  }
  Expect(queue_cases==78 && camera_cases==12,"numeric ingress finite membership");
  std::cout << "repair_numeric_ingress queue=" << queue_cases << " camera=" << camera_cases << std::endl;
}


void CheckRepairDependencyOrder()
{
  constexpr int low=std::numeric_limits<int>::min(), high=std::numeric_limits<int>::max();
  const std::array<int,9> edges={low,low+1,low/16,-1,0,1,high/16,high-1,high};
  auto distance=[](int a,int b)->uint64_t
  {
    const uint64_t ua=uint32_t(a)^uint32_t(0x80000000u),ub=uint32_t(b)^uint32_t(0x80000000u);
    return ua>=ub?ua-ub:ub-ua;
  };
  auto oracle=[&](glm::ivec3 coord,glm::ivec3 focus,bool active)
  {
    const uint64_t horizontal=active?std::max(distance(coord.x,focus.x),distance(coord.z,focus.z)):0;
    const uint64_t vertical=active?distance(coord.y,focus.y):0;
    return std::tuple<uint64_t,uint64_t,int,int,int>{horizontal,vertical,coord.x,coord.y,coord.z};
  };
  size_t keys=0,vectors=0,budgets=0;
  for(size_t index=0;index<edges.size();++index)for(bool active:{false,true})
  {
    const glm::ivec3 focus(edges[index],edges[(index+3)%9],edges[(index+6)%9]);
    std::vector<glm::ivec3> actual,expected;
    for(int x:edges)for(int y:edges)for(int z:edges)
    {
      const glm::ivec3 coord(x,y,z);
      Expect(cutum::RepairDependencyOrderKey(coord,focus,active)==oracle(coord,focus,active),"dependency key exact independent unsigned-distance oracle");
      actual.push_back(coord);++keys;
    }
    expected=actual;
    std::sort(actual.begin(),actual.end(),[&](auto a,auto b){return cutum::RepairDependencyOrderKey(a,focus,active)<cutum::RepairDependencyOrderKey(b,focus,active);});
    std::sort(expected.begin(),expected.end(),[&](auto a,auto b){return oracle(a,focus,active)<oracle(b,focus,active);});
    Expect(actual==expected,"dependency full sorted order including XYZ ties");++vectors;
  }
  for(int budget:{low,-1,0,1,2,3,4,7,8,9,16,high-1,high})
  {
    const int64_t scaled=std::max<int64_t>(1,budget)*2;
    const int64_t expected=std::min<int64_t>(16,std::max<int64_t>(4,scaled));
    Expect(cutum::RepairDependencyEnqueueBudget(budget)==expected,"dependency budget preserves exact original mathematical threshold");++budgets;
  }
  Expect(keys==13122 && vectors==18 && budgets==13,"dependency order finite membership");
  std::cout << "repair_dependency_order keys=" << keys << " vectors=" << vectors << " budgets=" << budgets << std::endl;
}


void CheckRepairFocusEnvelope()
{
  constexpr int low=std::numeric_limits<int>::min(), high=std::numeric_limits<int>::max();
  const std::array<int,13> edges={low,low+1,low+3,low+4,low/16,-4,0,4,high/16,high-4,high-3,high-1,high};
  const std::array<int,17> distances={low,-1,0,1,2,3,4,8,16,128,23167,23168,23169,23170,46340,high-1,high};
  const uint64_t max_width=uint64_t(std::floor(std::sqrt(double(high))));
  auto room=[](int axis,uint64_t extent)
  {
    const uint64_t index=uint32_t(axis)^uint32_t(0x80000000u);
    return index>=extent && uint64_t(0xffffffffu)-index>=extent;
  };
  auto block_chunk=[](int axis){const int64_t value=axis;return int(value/16-(value%16<0?1:0));};
  size_t cases=0;
  for(int x:edges)for(int z:edges)for(int distance:distances)for(bool block_derived:{false,true})
  {
    const glm::ivec3 focus(block_derived?block_chunk(x):x,0,block_derived?block_chunk(z):z);
    const uint64_t radius=uint64_t(std::max<int64_t>(1,distance))+1,width=radius*2+1;
    const uint64_t extent=std::max<uint64_t>(4,radius);
    const bool expected=width<=max_width && room(focus.x,extent) && room(focus.z,extent);
    const auto actual=cutum::TryRepairFocusEnvelope(distance,focus);
    Expect(actual.has_value()==expected,"focus source envelope exact index capacity and key room");
    if(actual)
    {
      Expect(uint64_t(actual->radius)==radius,"focus radius preserves exact request without clamping");
      Expect(uint64_t(actual->diameter)==width && uint64_t(actual->cells)==width*width,"focus scan index values exact");
      Expect(actual->prefetch_columns==(radius+1)*(radius+1),"focus prefetch reserve exact and representable");
      for(int dx:{-actual->radius,0,actual->radius})for(int dz:{-actual->radius,0,actual->radius})
        Expect(cutum::OffsetChunkForRepair(focus,{dx,0,dz}).has_value(),"qualified focus corners representable");
    }
    ++cases;
  }
  Expect(cases==5746,"focus envelope finite membership");
  std::cout << "repair_focus_envelope cases=" << cases << std::endl;
}


void CheckRepairConsumerPolicyJoin()
{
  using BypassSignature=bool(*)(bool,int64_t,bool,bool,int,int,bool);
  static_assert(std::is_same_v<decltype(&cutum::ShouldBypassRaAParkForCruiseFirstMesh),BypassSignature>);
  constexpr int low=std::numeric_limits<int>::min(), high=std::numeric_limits<int>::max();
  const std::array<int64_t,11> distances={-1,0,1,2,3,4,5,16,high,int64_t(high)+1,4294967295LL};
  size_t policy_cases=0,band_cases=0;
  for(int64_t distance:distances)for(bool hole:{false,true})for(bool starvation:{false,true})for(bool no_mesh:{false,true})for(bool consumer:{false,true})for(int scheduled:{0,3,4,8})
  {
    const bool near=distance>=0 && distance<=4;
    const bool pressure=(starvation||no_mesh||consumer) && scheduled<4;
    Expect(cutum::ShouldBypassRaAParkForCruiseFirstMesh(hole,distance,starvation,no_mesh,scheduled,4,consumer)==(near&&(hole||pressure)),"consumer policy uses exact wide distance without near alias");++policy_cases;
  }
  const std::array<int,9> edges={low,low+1,low/16,-1,0,1,high/16,high-1,high};
  auto biased=[](int value)->uint64_t{return uint32_t(value)^uint32_t(0x80000000u);};
  for(int slice:edges)for(int preferred:edges)
  {
    const uint64_t a=biased(slice),b=biased(preferred);
    const bool expected=a<=b?b-a<=2:a-b<=1;
    Expect(cutum::RepairSliceInPreferredBand(slice,preferred)==expected,"preferred band exact independent biased-key reference");++band_cases;
  }
  Expect(policy_cases==704 && band_cases==81,"consumer join finite membership");
  std::cout << "repair_consumer_join policy=" << policy_cases << " bands=" << band_cases << std::endl;
}

int main()
{
  constexpr int sea = 48;
  const glm::ivec3 ground{10, 0, 12};
  CoordSet seamed;
  CollectTerrainMeshDirtySeamed(ground, sea, sea, true, seamed);
  Expect(seamed.count(glm::ivec3(10, 3, 12)) == 1, "center slice at sea");
  Expect(seamed.count(glm::ivec3(9, 3, 12)) == 1, "west seam neighbor");
  Expect(seamed.count(glm::ivec3(10, 0, 12)) == 0,
          "sea-only range should not include cy=0");

  CoordSet narrow;
  CollectTerrainMeshDirtySeamed(ground, sea, sea, false, narrow);
  Expect(narrow.size() == 1, "no neighbors should mark one chunk slice");
  Expect(narrow.count(glm::ivec3(10, 3, 12)) == 1, "single cy at sea chunk");

  CoordSet wide_y;
  CollectTerrainMeshDirtySeamed(ground, 0, sea + cutum::CHUNK_SIZE * 2, true,
                                wide_y);
  const int cy0 = 0;
  const int cy1 = cutum::FloorDiv(sea + cutum::CHUNK_SIZE * 2, cutum::CHUNK_SIZE);
  const size_t expected_slices = static_cast<size_t>(cy1 - cy0 + 1);
  Expect(wide_y.count(glm::ivec3(10, 3, 12)) == 1, "wide y includes sea slice");
  size_t center_count = 0;
  for (const glm::ivec3 &coord : wide_y)
  {
    if (coord.x == ground.x && coord.z == ground.z)
    {
      ++center_count;
    }
  }
  Expect(center_count == expected_slices, "center column gets all cy slices");

  CheckSignedRepairDomains();
  CheckBlockBandDomains();
  CheckRepairDistanceDomains();
  CheckRepairPolicyDistancePipeline();
  CheckRepairDistanceSourceProtocol();
  CheckRepairFaceCoordinateDomains();
  CheckSeaSeamProfileDomains();
  CheckRepairBlockOriginsAndTraversal();
  CheckRepairNumericIngress();
  CheckRepairDependencyOrder();
  CheckRepairFocusEnvelope();
  CheckRepairConsumerPolicyJoin();
  std::cout << "terrain_mesh_dirty_seam_test: OK" << std::endl;
  return 0;
}
