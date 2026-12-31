#pragma once

#include "Core/UiPump.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Test/OrdinaryNewObservation.h"
#include "Diagnostics/MemoryAccounting/MergePendingBlockSource.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace cutum::merge_pending_source_fixture
{

namespace fs=std::filesystem;
using Json=nlohmann::json;

struct Probe
{
  struct Event
  {
    MergePendingAppendAdmission source;
    size_t entry{},delta{},actual_size{},actual_capacity{};
    bool finished{},success{},same_data{};
  };
  std::array<Event,6> events{};
  size_t count{};
  bool overflow{},deny{},denial_applied{};

  static void Before(void *context,const MergePendingAppendAdmission &a) noexcept
  {
    auto &probe=*static_cast<Probe *>(context);
    if (probe.count==probe.events.size())
    {
      probe.overflow=true;
      return;
    }
    auto &e=probe.events[probe.count++];
    e.source=a;
    std::lock_guard lock(observation::StateMutex);
    e.entry=observation::State.live;
    observation::State.peak=e.entry;
    if (probe.deny && a.supported && a.rows==4 && a.growth && a.new_array>1)
    {
      // These short authored row strings and the two hash requests fit below
      // this threshold. The next actual PendingBlock vector cannot fit.
      observation::State.max_single=a.new_array-1;
      probe.denial_applied=true;
    }
  }

  static void After(void *context,const MergePendingAppendAdmission &,bool success,
                    size_t rows,size_t capacity,const void *data) noexcept
  {
    auto &probe=*static_cast<Probe *>(context);
    auto &e=probe.events[probe.count-1];
    std::lock_guard lock(observation::StateMutex);
    e.delta=observation::State.peak-e.entry;
    e.actual_size=rows;
    e.actual_capacity=capacity;
    e.same_data=data==e.source.old_data;
    e.finished=true;
    e.success=success;
    observation::State.max_single=SIZE_MAX;
  }

  Json Rows() const
  {
    Json rows=Json::array();
    for (size_t i=0;i<count;++i)
    {
      const auto &e=events[i];
      const auto &a=e.source;
      rows.push_back({{"rows",a.rows},{"cap",a.capacity},{"next_cap",a.next_capacity},
          {"pack_rows",a.loaded_rows},{"pack_moved",a.pack_rows_moved},{"loaded_array",a.loaded_array},
          {"loaded_children",a.loaded_children},{"prior_pack_children",a.prior_pack_children},
          {"names_before",a.parent_names},{"loaded_replacement_shells",a.moved_from_shells},
          {"old_array",a.old_array},{"new_array",a.new_array},{"incoming_name_requests",a.incoming_names},
          {"incoming_names_retained",a.incoming_names_retained},{"fresh_hash_requests",a.hash_construction},
          {"copy_relocation",a.relocation_copy},{"additional_upper",a.additional},{"compound_upper",a.compound},
          {"supported",a.supported},{"overflow",a.overflow},{"growth",a.growth},{"copies_old",a.copies_old},
          {"measured_before",e.entry},{"measured_delta",e.delta},{"actual_size",e.actual_size},
          {"actual_capacity",e.actual_capacity},{"finished",e.finished},{"success",e.success},{"same_data",e.same_data}});
    }
    return rows;
  }
};

inline int Run(const char *reportPath)
{
  if (!reportPath||!*reportPath)
    return 1;
  const fs::path output(reportPath);
  if (fs::exists(output))
    return 1;
  Json report={{"schema","merge-pending-parent-append-source.v1"},{"checks",Json::array()}};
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
    if (!fs::create_directories(root/"first/blocks") || !fs::create_directories(root/"second/blocks"))
      throw std::runtime_error("fresh parent append fixture directories required");
    const auto write=[](const fs::path &path,const std::string &text) {
      std::ofstream file(path,std::ios::binary);
      file.write(text.data(),static_cast<std::streamsize>(text.size()));
      file.close();
      if (!file)
        throw std::runtime_error("write authored parent append source");
    };
    UBlockingWorkPump::Clear();
    ResourcePackManifest first,second;
    first.Id="parent_first";
    first.Root=root/"first";
    second.Id=std::string(37,'p');
    second.Root=root/"second";
    second.EffectivePriority=1;
    second.MergeMode=PackMergeMode::Duplicate;
    const std::vector<ResourcePackManifest> packs{first,second};
    std::array<std::string,6> names;
    std::array<size_t,2> children{};
    std::array<size_t,6> logicalBytes{};
    for (size_t i=0;i<names.size();++i)
    {
      const size_t pack=i<4?0:1;
      const auto local=std::string(129+i,static_cast<char>('a'+i));
      names[i]=pack?second.Id+"::"+local:local;
      const auto raw=Json{{"name",local},{"id",kPackBlockIdMin+700+i},
          {"types",Json::array({std::string(257,'t'),"solid"})},{"dig",{{"groups",{{"pickaxe",4}}}}},
          {"textures",Json::array({"missing","missing","missing","missing","missing","missing"})}}.dump();
      logicalBytes[i]=raw.size();
      write(packs[pack].Root/"blocks"/(std::to_string(i)+".json"),raw);
      const auto candidate=BoundCatalogCandidateSource(CatalogCandidateKind::Block,{raw.size()+1,raw.size(),false});
      children[pack]+=candidate.requested_heap_upper;
    }
    const auto payload=[&](const UBlockMergeRegistry &owner) {
      const auto &descs=owner.GetCubeDescriptors();
      return descs.size()==names.size()&&std::all_of(descs.begin(),descs.end(),[&](const auto &desc){
        if (desc.Id<kPackBlockIdMin+700 || desc.Id>=kPackBlockIdMin+706)
          return false;
        const auto i=desc.Id-(kPackBlockIdMin+700);
        return desc.Name==names[i]&&std::all_of(desc.Stems.begin(),desc.Stems.end(),
            [](const auto &stem){return stem=="missing";});
      });
    };
    UBlockMergeRegistry ordinary;
    ordinary.Rebuild(packs,nullptr,16); // No observer. The parent phase still qualifies production.
    const bool ordinaryKnown=ordinary.GetMutableSourceCertificate().known;
    check(payload(ordinary),"ordinary observer-absent Rebuild preserves the six authored merged rows");

    Probe normal;
    const MergePendingSourceObserver witness{&normal,Probe::Before,Probe::After};
    bool normalPayload=false,normalKnown=false;
    {
      observation::Scope requests;
      UBlockMergeRegistry owner;
      owner.Rebuild(packs,nullptr,16,&witness);
      normalPayload=payload(owner);
      normalKnown=owner.GetMutableSourceCertificate().known;
    }
    const auto counts=observation::Snapshot();
    check(normalPayload,"same actual Rebuild preserves all payloads with the borrowed witness");
    const auto width=UBlockMergeRegistry::SourceLayout().pending;
    const auto childWidth=UBlockMergeRegistry::SourceLayout().block;
    const auto array=[](size_t n,size_t width){
      const auto bytes=n*width;
      return bytes+NameStorageAlignmentSlack(bytes);
    };
    const std::array<size_t,6> caps{0,1,2,3,4,6};
    const std::array<size_t,6> next{1,2,3,4,6,6};
    bool declared=normal.count==names.size()&&!normal.overflow&&ordinaryKnown&&normalKnown&&!counts.live&&!counts.blocks;
    for (size_t i=0;i<normal.count;++i)
    {
      const auto &e=normal.events[i];
      const auto &a=e.source;
      const size_t pack=i<4?0:1, moved=pack?i-4:i;
      const bool growth=caps[i]!=next[i], copies=growth&&i>0;
      const auto prior=pack?children[0]:0;
      const auto newArray=growth?array(next[i],width):0;
      const auto copied=copies?prior+(moved?children[pack]:0)+a.parent_names:0;
      const auto oldArray=array(caps[i],width),loadedArray=array(pack?2:4,childWidth);
      declared=declared&&a.supported&&!a.overflow&&a.rows==i&&a.capacity==caps[i]&&a.next_capacity==next[i]&&
          a.pack_rows_moved==moved&&a.loaded_rows==(pack?2:4)&&a.loaded_children==children[pack]&&a.prior_pack_children==prior&&
          a.growth==growth&&a.copies_old==copies&&a.old_array==oldArray&&a.new_array==newArray&&a.loaded_array==loadedArray&&
          a.relocation_copy==copied&&a.hash_construction==2*184&&a.moved_from_shells==moved*184&&
          a.additional==newArray+copied+a.incoming_names+2*184&&
          a.compound==a.additional+oldArray+loadedArray+children[pack]+prior+a.parent_names+moved*184&&
          e.delta<=a.additional&&e.finished&&e.success&&e.actual_size==i+1&&
          e.actual_capacity==next[i]&&e.same_data==!growth;
    }
    check(declared,"actual PendingBlock append declares and consumes the current source before construction");
    report["ordinary_known_without_observer"]=ordinaryKnown;
    report["witnessed_known"]=normalKnown;
    report["authored_logical_bytes"]=logicalBytes;
    report["authored_pack_children"]=children;
    report["normal"]=normal.Rows();
    report["layout"]={{"pending",width},{"block",childWidth},{"loaded_receipt",sizeof(ResourceBlockLoadedRowsSource)},
        {"append_admission",sizeof(MergePendingAppendAdmission)},{"tracker",sizeof(MergePendingBlockSource)},
        {"merge",sizeof(UBlockMergeRegistry)},{"existing_block_receipt",sizeof(ResourceBlockSourceReceipt)}};
    if (declared)
    {
      Probe refusal;
      refusal.deny=true;
      const MergePendingSourceObserver deny{&refusal,Probe::Before,Probe::After};
      bool threw=false,unqualified=false;
      {
        observation::Scope requests;
        UBlockMergeRegistry owner;
        try {owner.Rebuild(packs,nullptr,16,&deny);}
        catch (const std::bad_alloc &) {threw=true;unqualified=!owner.GetMutableSourceCertificate().known;}
      }
      const auto denied=observation::Snapshot();
      const auto &failed=refusal.events[4];
      check(threw&&unqualified&&refusal.denial_applied&&refusal.count==5&&failed.finished&&!failed.success&&
          failed.same_data&&failed.actual_size==4&&failed.actual_capacity==4&&denied.refusals>=1&&!denied.live&&!denied.blocks,
          "one real parent array refusal preserves the old shape and commits no source");
      ordinary.Rebuild(packs,nullptr,16);
      check(payload(ordinary)&&ordinary.GetMutableSourceCertificate().known,
          "ordinary exact retry preserves payload and qualification");
      report["refusal"]=refusal.Rows();

      write(second.Root/"blocks/bad.json","{");
      UBlockMergeRegistry malformed;
      malformed.Rebuild(packs,nullptr,16);
      check(payload(malformed)&&!malformed.GetBlockFileSource().supported&&!malformed.GetMutableSourceCertificate().known,
          "failed logical source stays unqualified without hiding valid rows");

      // The parent load handoff cannot infer an overflow from valid tiny files.
      // Inject one invalid POD declaration without running any loader allocation.
      MergePendingBlockSource unknown;
      std::vector<ResourcePackBlock> loaded(1);
      unknown.BeginPack(loaded,{loaded.data(),loaded.size(),loaded.capacity(),0,false,true});
      std::vector<ResourcePackBlock> dummyPending;
      const auto invalid=unknown.Before(dummyPending,loaded.front(),first);
      check(invalid.overflow&&!invalid.supported&&invalid.additional==0&&invalid.compound==0,
          "overflow input cannot declare any parent append bytes");
    }
  }
  catch (const std::exception &error)
  {
    report["exception"]=error.what();
    check(false,"fixture completed");
  }
  report["failures"]=failures;
  report["status"]=failures?"FAIL":"PASS_SCOPED_PENDING_PARENT_APPEND_SOURCE";
  std::ofstream file(output,std::ios::binary);
  file<<report.dump(2)<<'\n';
  file.close();
  return !file||failures?1:0;
}

} // namespace cutum::merge_pending_source_fixture
