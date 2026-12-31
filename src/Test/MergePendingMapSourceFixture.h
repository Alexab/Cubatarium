#pragma once

#include "Core/UiPump.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Test/OrdinaryNewObservation.h"
#include "Diagnostics/MemoryAccounting/MergePendingBlockSource.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>

namespace cutum::merge_pending_map_source_fixture
{

namespace fs=std::filesystem;
using Json=nlohmann::json;

struct Probe
{
  struct Event
  {
    MergePendingMapAdmission source;
    size_t before_live{},after_live{},delta{},actual_rows{},actual_buckets{};
    bool finished{},success{};
  };
  std::array<Event,12> events{};
  size_t count{};
  bool overflow{},deny{},denial_applied{};

  static void Before(void *ctx,const MergePendingMapAdmission &a) noexcept
  {
    auto &probe=*static_cast<Probe *>(ctx);
    if (probe.count==probe.events.size())
    {
      probe.overflow=true;
      return;
    }
    auto &row=probe.events[probe.count++];
    row.source=a;
    std::lock_guard lock(observation::StateMutex);
    row.before_live=observation::State.live;
    observation::State.peak=row.before_live;
    if (probe.deny&&a.supported&&a.map_rows==8&&a.old_buckets==8&&a.next_buckets==64&&a.new_buckets==1024)
    {
      observation::State.max_single=a.new_buckets-1;
      probe.denial_applied=true;
    }
  }

  static void After(void *ctx,const MergePendingMapAdmission &,bool success,size_t rows,size_t buckets) noexcept
  {
    auto &probe=*static_cast<Probe *>(ctx);
    auto &row=probe.events[probe.count-1];
    std::lock_guard lock(observation::StateMutex);
    row.delta=observation::State.peak-row.before_live;
    row.after_live=observation::State.live;
    row.actual_rows=rows;
    row.actual_buckets=buckets;
    row.finished=true;
    row.success=success;
    observation::State.max_single=SIZE_MAX;
  }

  Json Rows() const
  {
    Json result=Json::array();
    for (size_t i=0;i<count;++i)
    {
      const auto &e=events[i];
      const auto &a=e.source;
      result.push_back({{"pending_rows",a.pending.rows},{"pending_array",a.pending.array},
          {"pending_children",a.pending.children},{"pending_names",a.pending.names},
          {"map_rows",a.map_rows},{"old_buckets",a.old_buckets},{"next_buckets",a.next_buckets},
          {"current_map",a.current_map},{"replaced_child",a.replaced_child},
          {"temp_default",a.temp_default},{"temp_copy",a.temp_copy},{"temp_rename",a.temp_rename},
          {"new_node",a.new_node},{"new_key",a.new_key},{"new_buckets",a.new_buckets},
          {"mapped_default",a.mapped_default},{"mapped_copy",a.mapped_copy},
          {"additional",a.additional},{"compound",a.compound},
          {"inserting",a.inserting},{"supported",a.supported},{"overflow",a.overflow},
          {"before_live",e.before_live},{"after_live",e.after_live},{"observed_delta",e.delta},
          {"actual_rows",e.actual_rows},{"actual_buckets",e.actual_buckets},
          {"finished",e.finished},{"success",e.success}});
    }
    return result;
  }
};

inline int Run(const char *reportPath)
{
  if (!reportPath||!*reportPath)
    return 1;
  const fs::path output(reportPath);
  if (fs::exists(output))
    return 1;
  Json report={{"schema","merge-pending-to-map-source.v1"},{"checks",Json::array()}};
  size_t failures=0;
  const auto check=[&](bool okay,const char *label) {
    report["checks"].push_back({{"check",label},{"passed",okay}});
    if (!okay)
    {
      ++failures;
      if (!report.contains("first_failure"))
        report["first_failure"]=label;
    }
  };
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");
    const auto write=[](const fs::path &path,const std::string &text) {
      std::ofstream file(path,std::ios::binary);
      file.write(text.data(),static_cast<std::streamsize>(text.size()));
      file.close();
      if (!file)
        throw std::runtime_error("write authored pending-to-map source");
    };
    UBlockingWorkPump::Clear();
    std::vector<ResourcePackManifest> packs(4);
    const std::array<std::string,4> ids{"original","skip","override",std::string(129,'p')};
    for (size_t i=0;i<packs.size();++i)
    {
      auto &pack=packs[i];
      pack.Id=ids[i];
      pack.Root=root/std::to_string(i);
      pack.EffectivePriority=static_cast<int>(i);
      if (!fs::create_directories(pack.Root/"blocks"))
        throw std::runtime_error("fresh pending-to-map fixture directory required");
    }
    packs[2].MergeMode=PackMergeMode::Override;
    packs[3].MergeMode=PackMergeMode::Duplicate;
    const std::array<std::string,6> stems{"missing","missing","missing","missing","missing","missing"};
    const std::string shared(129,'s'),duplicate(47,'d');
    const std::string oldDigKey(115,'o'),newDigKey(129,'u');
    std::map<BlockId,std::string> expected;
    std::vector<size_t> authoredBytes;
    size_t authoredChildren=0;
    const auto row=[&](size_t pack,const std::string &file,const std::string &name,BlockId id,bool wideGroups) {
      Json types=Json::array({std::string(89,'t')});
      Json groups={{std::string(31,'q'),4}};
      if (wideGroups)
      {
        groups=Json::object();
        for (size_t i=0;i<64;++i)
          groups["g"+std::to_string(i)]=4;
        groups[pack==2?newDigKey:oldDigKey]=7;
      }
      const auto raw=Json{{"name",name},{"id",id},{"types",types},{"dig",{{"groups",groups}}},
          {"textures",stems}}.dump();
      write(packs[pack].Root/"blocks"/(file+".json"),raw);
      authoredBytes.push_back(raw.size());
      authoredChildren+=BoundCatalogCandidateSource(CatalogCandidateKind::Block,{raw.size()+1,raw.size(),false}).requested_heap_upper;
    };
    constexpr BlockId idBase=kPackBlockIdMin+900;
    for (size_t i=0;i<8;++i)
    {
      const auto name=i?std::string(35,static_cast<char>('a'+i)):shared;
      row(0,std::to_string(i),name,static_cast<BlockId>(idBase+i),i==0);
      if (i)
        expected.emplace(static_cast<BlockId>(idBase+i),name);
    }
    row(1,"skip_existing",shared,idBase+20,false);
    row(1,"ninth","ninth_unique",idBase+21,false);
    expected.emplace(idBase+21,"ninth_unique");
    row(2,"override",shared,idBase+22,true);
    expected.emplace(idBase+22,shared);
    row(3,"duplicate",duplicate,idBase+23,false);
    expected.emplace(idBase+23,packs[3].Id+"::"+duplicate);
    Json keyGrowth;
    bool keyProof=false;
    {
      // Same pinned loader and assignments on detached fixture values.
      // Finish this confirmation before any ordinary-new Rebuild epoch.
      const auto baseRows=UResourcePack::LoadBlocks(packs[0]);
      const auto replacementRows=UResourcePack::LoadBlocks(packs[2]);
      const auto baseShared=std::find_if(baseRows.begin(),baseRows.end(),
          [&](const auto &block){return block.Definition.Name==shared;});
      if (baseShared==baseRows.end()||replacementRows.size()!=1)
        throw std::runtime_error("missing fixed DigGroups source rows");
      const auto &incoming=replacementRows.front().Definition;
      BlockDefinition oldTemporary,oldMapped,newTemporary;
      oldTemporary=baseShared->Definition;
      oldMapped=oldTemporary;
      newTemporary=incoming;
      const auto oldEntry=oldMapped.DigGroups.find(oldDigKey);
      const auto newEntry=newTemporary.DigGroups.find(newDigKey);
      if (oldEntry==oldMapped.DigGroups.end()||newEntry==newTemporary.DigGroups.end())
        throw std::runtime_error("missing long DigGroups keys");
      std::string copied=oldEntry->first;
      const auto initialCapacity=copied.capacity();
      copied=newEntry->first;
      NameStorageSourceLayout textLayout;
      textLayout.string_sso=15;
      textLayout.string_max=copied.max_size();
      NameStorageEnvelope math{0,true,false};
      const auto exactOld=NameStorageStringGrowth(127,129,textLayout,math);
      const auto fresh=NameStorageStringGrowth(15,129,textLayout,math);
      const auto envelope=NameStorageStringGrowth(128,129,textLayout,math);
      const auto bucket9=incoming.DigGroups.bucket("g9");
      const auto bucket30=incoming.DigGroups.bucket("g30");
      const auto tempBucket9=newTemporary.DigGroups.bucket("g9");
      const auto tempBucket30=newTemporary.DigGroups.bucket("g30");
      const bool reordered=!std::equal(incoming.DigGroups.begin(),incoming.DigGroups.end(),
          newTemporary.DigGroups.begin(),newTemporary.DigGroups.end(),
          [](const auto &a,const auto &b){return a.first==b.first;});
      keyProof=incoming.DigGroups.size()==65&&oldMapped.DigGroups.size()==65&&newTemporary.DigGroups.size()==65&&
          incoming.DigGroups.bucket_count()==512&&newTemporary.DigGroups.bucket_count()==128&&
          oldMapped.DigGroups.bucket_count()==128&&oldEntry->first.capacity()==127&&
          initialCapacity==127&&newEntry->first.size()==129&&copied.capacity()==190&&
          math.supported&&!math.overflow&&fresh==144&&exactOld==191&&envelope==193&&
          bucket9==429&&bucket30==45&&tempBucket9==45&&tempBucket30==45&&reordered;
      keyGrowth={{"parsed_groups",incoming.DigGroups.size()},{"parsed_buckets",incoming.DigGroups.bucket_count()},
          {"temporary_buckets",newTemporary.DigGroups.bucket_count()},{"old_mapped_buckets",oldMapped.DigGroups.bucket_count()},
          {"old_mapped_capacity",oldEntry->first.capacity()},{"incoming_length",newEntry->first.size()},
          {"reuse_capacity_after_assignment",copied.capacity()},{"fresh_request",fresh},
          {"exact_127_request",exactOld},{"order_independent_request",envelope},
          {"loaded_bucket_pair",Json::array({bucket9,bucket30})},{"temporary_bucket_pair",Json::array({tempBucket9,tempBucket30})},
          {"observed_key_reorder",reordered},
          {"pass",keyProof}};
    }
    report["dig_group_key_growth"]=std::move(keyGrowth);
    const auto matches=[&](const UBlockMergeRegistry &owner) {
      const auto &descs=owner.GetCubeDescriptors();
      return descs.size()==expected.size()&&std::all_of(descs.begin(),descs.end(),[&](const auto &desc){
        const auto it=expected.find(desc.Id);
        return it!=expected.end()&&desc.Name==it->second&&desc.Stems==stems;
      });
    };
    UBlockMergeRegistry ordinary;
    ordinary.Rebuild(packs,nullptr,16);
    const bool ordinaryKnown=ordinary.GetMutableSourceCertificate().known;
    check(matches(ordinary),"ordinary no-observer Rebuild preserves insert, override, skip and duplicate payloads");

    Probe normal;
    const MergePendingMapObserver observer{&normal,Probe::Before,Probe::After};
    MergePendingSourceObserver witness;
    witness.map=&observer;
    bool normalPayload=false,normalKnown=false;
    {
      observation::Scope requests;
      UBlockMergeRegistry owner;
      owner.Rebuild(packs,nullptr,16,&witness);
      normalPayload=matches(owner);
      normalKnown=owner.GetMutableSourceCertificate().known;
    }
    const auto counts=observation::Snapshot();
    check(normalPayload,"same witnessed Rebuild preserves all merged values");

    size_t rehashes=0,replacements=0,renames=0;
    const auto layout=UBlockMergeRegistry::SourceLayout();
    const auto pendingBytes=13*layout.pending;
    const auto pendingArray=pendingBytes+NameStorageAlignmentSlack(pendingBytes);
    bool declared=keyProof&&ordinaryKnown&&normalKnown&&!normal.overflow&&normal.count==11&&!counts.live&&!counts.blocks;
    for (size_t i=0;i<normal.count;++i)
    {
      const auto &e=normal.events[i];
      const auto &a=e.source;
      const bool replacement=i==9;
      const size_t rowsBefore=i<9?i:9;
      const size_t oldBuckets=i<9?8:64;
      const size_t nextBuckets=i<8?8:64;
      if (a.new_buckets)
        ++rehashes;
      if (!a.inserting)
        ++replacements;
      if (a.temp_rename)
        ++renames;
      declared=declared&&a.supported&&!a.overflow&&a.pending.supported&&!a.pending.overflow&&
          a.pending.rows==12&&a.pending.array==pendingArray&&a.pending.children==authoredChildren&&a.pending.names>0&&
          a.map_rows==rowsBefore&&a.old_buckets==oldBuckets&&a.next_buckets==nextBuckets&&a.inserting==!replacement&&
          a.new_node==(replacement?0:layout.merged_node)&&a.mapped_default==(replacement?0:184)&&
          a.new_buckets==(i==8?1024:0)&&(replacement?a.replaced_child&&a.mapped_copy==193&&!a.new_key:!a.replaced_child)&&
          a.temp_default==184&&a.temp_copy>0&&(a.temp_rename!=0)==(i==10)&&
          a.additional==a.temp_default+a.temp_copy+a.temp_rename+a.new_node+a.new_key+a.new_buckets+a.mapped_default+a.mapped_copy&&
          a.compound==a.additional+a.pending.array+a.pending.children+a.pending.names+a.current_map&&
          e.delta<=a.additional&&e.finished&&e.success&&e.actual_rows==rowsBefore+!replacement&&e.actual_buckets==nextBuckets;
    }
    declared=declared&&rehashes==1&&replacements==1&&renames==1;
    check(declared,"prod declares pending-to-map overlap before temporary MergedEntry construction");
    report["ordinary_known_without_observer"]=ordinaryKnown;
    report["witnessed_known"]=normalKnown;
    report["authored_leaf_bytes"]=authoredBytes;
    report["authored_pending_children"]=authoredChildren;
    report["fixed_rehashes"]=rehashes;
    report["fixed_replacements"]=replacements;
    report["fixed_qualified_renames"]=renames;
    report["normal"]=normal.Rows();
    report["layout"]={{"pending",layout.pending},{"map_node",layout.merged_node},{"merge",sizeof(UBlockMergeRegistry)},
        {"existing_block_receipt",sizeof(ResourceBlockSourceReceipt)},{"pending_live_stack",sizeof(MergePendingLiveSource)},
        {"map_admission_stack",sizeof(MergePendingMapAdmission)},{"observer_stack",sizeof(MergePendingSourceObserver)}};
    if (declared)
    {
      Probe refusal;
      refusal.deny=true;
      const MergePendingMapObserver deny{&refusal,Probe::Before,Probe::After};
      witness.map=&deny;
      bool threw=false,unknown=false;
      {
        observation::Scope requests;
        UBlockMergeRegistry owner;
        try {owner.Rebuild(packs,nullptr,16,&witness);}
        catch (const std::bad_alloc &) {threw=true;unknown=!owner.GetMutableSourceCertificate().known;}
      }
      const auto denied=observation::Snapshot();
      const auto &failed=refusal.events[8];
      check(threw&&unknown&&refusal.denial_applied&&refusal.count==9&&failed.finished&&!failed.success&&
          failed.actual_rows==8&&failed.actual_buckets==8&&failed.before_live==failed.after_live&&
          denied.refusals>=1&&!denied.live&&!denied.blocks,
          "real outer bucket refusal retains old map shape and retires the temporary and unlinked node");
      report["refusal"]=refusal.Rows();

      UBlockMergeRegistry retry;
      retry.Rebuild(packs,nullptr,16);
      check(matches(retry)&&retry.GetMutableSourceCertificate().known,"fresh exact Rebuild retry restores all payloads and source");

      write(packs[1].Root/"blocks/bad.json","{");
      Probe malformed;
      const MergePendingMapObserver malformedObserver{&malformed,Probe::Before,Probe::After};
      witness.map=&malformedObserver;
      UBlockMergeRegistry poisoned;
      poisoned.Rebuild(packs,nullptr,16,&witness);
      bool failClosed=malformed.count==11;
      for (size_t i=0;i<malformed.count;++i)
      {
        const auto &a=malformed.events[i].source;
        failClosed=failClosed&&!a.supported&&!a.additional&&!a.compound;
      }
      check(matches(poisoned)&&!poisoned.GetBlockFileSource().supported&&!poisoned.GetMutableSourceCertificate().known&&failClosed,
          "unsupported same-invocation source keeps row allocations unqualified and valid payloads unchanged");
      report["unsupported"]=malformed.Rows();
    }
  }
  catch (const std::exception &error)
  {
    report["exception"]=error.what();
    check(false,"fixture completed");
  }
  report["failures"]=failures;
  report["status"]=failures?"FAIL":"PASS_SCOPED_PENDING_TO_MAP_SOURCE";
  std::ofstream file(output,std::ios::binary);
  file<<report.dump(2)<<'\n';
  file.close();
  return !file||failures?1:0;
}

} // namespace cutum::merge_pending_map_source_fixture
