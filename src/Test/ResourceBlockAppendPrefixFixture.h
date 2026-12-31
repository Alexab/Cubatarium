#pragma once
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockAppendSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include "Test/OrdinaryNewObservation.h"
#include <array>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum::resource_block_append_prefix_fixture
{
namespace fs=std::filesystem;using Json=nlohmann::json;
struct Probe
{
  struct Event {ResourceBlockAppendAdmission source;size_t logical_bytes{},entry_live{},observed_delta{};bool success{};};
  std::array<Event,17> events{};
  std::array<std::string,17> names;
  size_t candidates{},attempts{},successes{},growths{},payload{},current{},current_bytes{},max_additional{},max_compound{},max_observed_delta{};
  uintptr_t owner{};bool okay{true},deny_growth{},denied{},failure_shape{};
  size_t entry_live{},denial_array{},denial_old_size{};
  static bool Values(const std::vector<ResourcePackBlock> &blocks,const Probe &p) noexcept
  {
    for(const auto &row:blocks){const auto index=static_cast<size_t>(row.Definition.Id-(kPackBlockIdMin+600));
      if(index>=17||row.Definition.Name!=p.names[index]||row.Definition.Types.size()!=2||row.Definition.Types[1]!="solid"||
          row.Definition.Types[0].size()!=(index==0?4097:129)||row.Definition.DigGroups.size()!=2)return false;
      const auto pick=row.Definition.DigGroups.find("pickaxe"),shovel=row.Definition.DigGroups.find("shovel");
      if(pick==row.Definition.DigGroups.end()||shovel==row.Definition.DigGroups.end()||pick->second!=4||shovel->second!=3)return false;
      if(!std::all_of(row.TextureStems.begin(),row.TextureStems.end(),[](const auto &s){return s=="same";}))return false;
    }return true;
  }
  static void Candidate(void *v,const ResourceBlockSourceReceipt &,const CatalogJsonSourceShape &input,bool closed) noexcept
  {
    auto &p=*static_cast<Probe *>(v);++p.candidates;p.current_bytes=input.bytes;
    p.current=BoundCatalogCandidateSource(CatalogCandidateKind::Block,{input.bytes+1,input.bytes,false}).requested_heap_upper;
    p.okay=p.okay&&closed&&input.success&&input.kind==CatalogJsonKind::ResourceBlocks;
  }
  static void Before(void *v,const ResourceBlockSourceReceipt &out,const ResourceBlockAppendAdmission &a) noexcept
  {
    auto &p=*static_cast<Probe *>(v);const auto before=observation::Snapshot();
    const size_t next=a.size==a.capacity?std::max(a.size+1,a.capacity+a.capacity/2):a.capacity;
    const size_t oldArray=a.capacity?a.capacity*sizeof(ResourcePackBlock)+39:0;
    const size_t newArray=a.size==a.capacity?next*sizeof(ResourcePackBlock)+39:0;
    const size_t additional=16384+newArray+2*p.payload;
    const size_t compound=oldArray+p.payload+p.current+additional;
    const auto after=observation::Snapshot();if(!p.owner)p.owner=a.vector_identity;
    ++p.attempts;if(a.growth)++p.growths;
    p.max_additional=std::max(p.max_additional,additional);p.max_compound=std::max(p.max_compound,compound);
    p.okay=p.okay&&a.supported&&!a.overflow&&a.size==p.successes&&a.retained_payload_upper==p.payload&&
        a.incoming_source_upper==p.current&&a.next_capacity==next&&a.old_array_upper==oldArray&&a.new_array_upper==newArray&&
        a.additional_upper==additional&&a.compound_upper==compound&&a.vector_identity==p.owner&&
        out.append_attempts==p.attempts&&out.appended_rows==p.successes&&out.append_growth_attempts==p.growths&&
        out.QualifiedAppendLocalPeakSourceUpper()==p.max_compound&&before.attempts==after.attempts&&before.live==after.live;
    p.entry_live=after.live;
    if(p.attempts<=p.events.size())p.events[p.attempts-1]={a,p.current_bytes,p.entry_live,0,false};else p.okay=false;
    std::lock_guard lock(observation::StateMutex);observation::State.peak=observation::State.live;
    // Finite deterministic vector allocation refusal, not a gameplay cap.
    if(p.deny_growth&&a.size==13&&a.growth){p.denied=true;p.denial_array=a.new_array_upper;p.denial_old_size=a.size;
      observation::State.max_single=a.new_array_upper-1;}
  }
  static void After(void *v,const ResourceBlockSourceReceipt &out,const ResourceBlockAppendAdmission &a,
      const std::vector<ResourcePackBlock> &blocks,bool success) noexcept
  {
    auto &p=*static_cast<Probe *>(v);const auto state=observation::Snapshot();
    const size_t delta=state.peak>=p.entry_live?state.peak-p.entry_live:0;
    p.max_observed_delta=std::max(p.max_observed_delta,delta);
    if(p.attempts&&p.attempts<=p.events.size()){p.events[p.attempts-1].observed_delta=delta;p.events[p.attempts-1].success=success;}else p.okay=false;
    p.okay=p.okay&&state.epoch>0&&delta<=a.additional_upper&&Values(blocks,p);
    if(success){++p.successes;p.payload+=p.current;
      p.okay=p.okay&&blocks.size()==p.successes&&blocks.capacity()==a.next_capacity&&out.appended_rows==p.successes;
    }else{
      p.failure_shape=blocks.size()==a.size&&blocks.capacity()==a.capacity&&reinterpret_cast<uintptr_t>(blocks.data())==a.data_identity&&Values(blocks,p);
      p.okay=p.okay&&p.failure_shape&&out.appended_rows==p.successes;
    }
    std::lock_guard lock(observation::StateMutex);observation::State.max_single=SIZE_MAX;
  }
};
inline Json Events(const Probe &p)
{
  Json rows=Json::array();for(size_t i=0;i<std::min(p.attempts,p.events.size());++i){const auto &e=p.events[i];const auto &a=e.source;
    rows.push_back({{"n",a.size},{"capacity",a.capacity},{"next_capacity",a.next_capacity},{"logical_bytes",e.logical_bytes},
      {"prior_payload_source",a.retained_payload_upper},{"incoming_row_source",a.incoming_source_upper},{"old_array_source",a.old_array_upper},
      {"new_array_source",a.new_array_upper},{"additional_source",a.additional_upper},{"compound_source",a.compound_upper},
      {"supported",a.supported},{"overflow",a.overflow},{"growth",a.growth},{"success",e.success},
      {"entry_observed_live",e.entry_live},{"observed_additional_delta",e.observed_delta}});
  }return rows;
}
inline std::string Row(int index,const std::string &name)
{
  return "{\"name\":\""+name+"\",\"displayName\":\""+std::string(257,'d')+"\",\"id\":"+std::to_string(kPackBlockIdMin+600+index)+
      ",\"types\":[\""+std::string(index==0?4097:129,'t')+"\",\"solid\",42],\"dig\":{\"groups\":{\"pickaxe\":4,\"shovel\":3}},"
      "\"textures\":[\"same\",\"same\",\"same\",\"same\",\"same\",\"same\"]}";
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path path(reportPath);if(fs::exists(path)){std::cerr<<"fresh append report required\n";return 1;}
  Json report={{"schema","resource-block-append-prefix-source.v1"},{"status","FAIL"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool okay,const char *name){report["checks"].push_back({{"check",name},{"passed",okay}});if(!okay){++failures;if(!report.contains("first_failure"))report["first_failure"]=name;}};
  try{
    const auto root=path.parent_path()/(path.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh owned fixture root required");
    for(const auto *name:{"full/blocks","skip/blocks","syntax/blocks"})fs::create_directories(root/name);
    const auto write=[](const fs::path &p,const std::string &s){std::ofstream f(p,std::ios::binary);f.write(s.data(),static_cast<std::streamsize>(s.size()));if(!f)throw std::runtime_error("authored write failed");};
    Probe normal;size_t source_sum=0;
    for(int i=0;i<17;++i){normal.names[i]=i?"append_"+std::to_string(i):std::string(129,'n');const auto text=Row(i,normal.names[i]);
      write(root/"full/blocks"/(std::to_string(i)+".json"),text);source_sum+=BoundCatalogCandidateSource(CatalogCandidateKind::Block,{text.size()+1,text.size(),false}).requested_heap_upper;}
    ResourcePackManifest manifest;manifest.Id="append";manifest.Root=root/"full";
    // Warm streams/parser globals outside the actual ordinary-new epoch.
    {const auto warm=UResourcePack::LoadBlocks(manifest);check(warm.size()==17&&Probe::Values(warm,normal),"17 authored ordinary values survive original loader semantics");}
    ResourceBlockSourceReceipt source;ResourceBlockSourceObserver observer{&normal,Probe::Candidate,Probe::Before,Probe::After};observation::Counts counts;bool values=false;
    {observation::Scope epoch;const auto blocks=UResourcePack::LoadBlocks(manifest,&source,&observer);values=blocks.size()==17&&Probe::Values(blocks,normal);}
    counts=observation::Snapshot();
    check(normal.attempts==17&&normal.okay,"source declaration is published before every real Append with current live row prefix");
    check(values,"17 complete output rows preserve names/types/dig groups/textures");
    check(normal.successes==17&&source.append_attempts==17&&source.appended_rows==17&&source.append_growth_attempts==8&&normal.growths==8,
        "natural MSVC capacities give17commits and8growth attempts without copying source rows into history");
    check(normal.payload==source_sum&&source.QualifiedAppendLocalPeakSourceUpper()==normal.max_compound&&source.append_local_peak_source_upper>0,
        "each simultaneously live row source is counted once; compound maximum is not summed historical Append peaks");
    check(counts.live==0&&counts.blocks==0&&normal.max_observed_delta<=normal.max_additional,"same epoch per-Append measured differential fits prospective additional source and local owners retire0");
    report["normal"]={{"attempts",normal.attempts},{"commits",normal.successes},{"growths",normal.growths},{"retained_rows_source",normal.payload},
        {"local_compound_source_max",normal.max_compound},{"additional_source_max",normal.max_additional},{"observed_additional_peak_max",normal.max_observed_delta},
        {"final_live",counts.live},{"final_blocks",counts.blocks},{"events",Events(normal)}};
    Probe denial;denial.names=normal.names;denial.deny_growth=true;ResourceBlockSourceReceipt failed;
    ResourceBlockSourceObserver failObserver{&denial,Probe::Candidate,Probe::Before,Probe::After};bool threw=false;
    {observation::Scope epoch;try{const auto ignored=UResourcePack::LoadBlocks(manifest,&failed,&failObserver);}catch(const std::bad_alloc &){threw=true;}}
    const auto denied=observation::Snapshot();
    check(threw&&denial.denied&&denial.okay&&denial.failure_shape&&denial.denial_old_size==13&&denial.denial_array>4096&&
        failed.append_attempts==14&&failed.appended_rows==13&&denied.refusals>=1&&denied.live==0&&denied.blocks==0,
        "one predicted array allocation refusal preserves original vector and does not commit failed row source");
    report["refusal"]={{"threw",threw},{"before_size",denial.denial_old_size},{"array_source_request",denial.denial_array},
        {"append_attempts",failed.append_attempts},{"committed_rows",failed.appended_rows},{"old_vector_unchanged",denial.failure_shape},{"refusals",denied.refusals},{"final_live",denied.live},{"events",Events(denial)}};
    Probe retry;retry.names=normal.names;ResourceBlockSourceReceipt restored;ResourceBlockSourceObserver retryObserver{&retry,Probe::Candidate,Probe::Before,Probe::After};bool exact=false;
    {observation::Scope epoch;const auto blocks=UResourcePack::LoadBlocks(manifest,&restored,&retryObserver);exact=blocks.size()==17&&Probe::Values(blocks,retry);}
    check(exact&&retry.okay&&retry.successes==17&&restored.QualifiedAppendLocalPeakSourceUpper()==source.QualifiedAppendLocalPeakSourceUpper(),"exact source retry restores all17values and same declared compound maximum");
    // Two equal names in separate files are distinct retained vector records.
    write(root/"skip/blocks/one.json",Row(1,"same_name"));write(root/"skip/blocks/two.json",Row(2,"same_name"));
    write(root/"skip/blocks/empty.json",R"({"name":"","id":0})");write(root/"skip/blocks/wrong.json",R"({"name":7,"id":1})");
    auto skips=manifest;skips.Root=root/"skip";ResourceBlockSourceReceipt skipped;const auto duplicateRows=UResourcePack::LoadBlocks(skips,&skipped);
    check(duplicateRows.size()==2&&duplicateRows[0].Definition.Name=="same_name"&&duplicateRows[1].Definition.Name=="same_name"&&
        skipped.files==4&&skipped.append_attempts==2&&skipped.appended_rows==2&&skipped.QualifiedAppendLocalPeakSourceUpper()>0,
        "decoded skip/type error never commits a row;duplicate-name files remain two distinct live vector records");
    write(root/"syntax/blocks/one.json",Row(1,"syntax_valid"));write(root/"syntax/blocks/bad.json","{");
    auto syntax=manifest;syntax.Root=root/"syntax";ResourceBlockSourceReceipt unknown;const auto partial=UResourcePack::LoadBlocks(syntax,&unknown);
    check(partial.size()==1&&!unknown.supported&&unknown.QualifiedAppendLocalPeakSourceUpper()==0,"unfed failed logical stream keeps sourceunknown0 without changing partial output policy");
    auto merge=std::make_shared<UBlockMergeRegistry>();merge->Rebuild({manifest},{},16);CatalogRuntimeDomain once,aliases;once.Merge(merge);for(int i=0;i<64;++i)aliases.Merge(merge);
    const auto a=once.MergeBlockSource(),many=aliases.MergeBlockSource();
    check(a.appended_rows==17&&a.append_attempts==17&&a.append_local_peak_source_upper==source.append_local_peak_source_upper&&many.appended_rows==17&&
        many.append_local_peak_source_upper==a.append_local_peak_source_upper&&aliases.MergeBlockSourceOwners()==1,"ordinary real Rebuild carries same-lock Append source metadata and64aliases deduplicate");
    check(merge->GetMutableSourceCertificate().kind==MutableMergeSourceCertificate::Kind::Rebuild&&merge->RetainedMutableSourceUpper()>0,"coherent known-entry Rebuild has separate retained source;private Append operation peak is not its certificate");
#if defined(_WIN64)&&defined(_MSVC_STL_VERSION)&&_ITERATOR_DEBUG_LEVEL==0
    static_assert(sizeof(ResourceBlockSourceReceipt)==80);
    check(sizeof(UBlockMergeRegistry)==592+sizeof(MutableMergeSourceCertificate)+sizeof(MutableMergeRetainedComponents)&&sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)==608+sizeof(MutableMergeSourceCertificate)+sizeof(MutableMergeRetainedComponents),"receipt80,retained40 and current component ledger72 are separate inline source metadata");
    report["layout"]={{"block_source_receipt",sizeof(ResourceBlockSourceReceipt)},{"registry",sizeof(UBlockMergeRegistry)},{"coallocation",sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)},
        {"new_inline_delta",32},{"retained_metadata_delta",sizeof(MutableMergeSourceCertificate)},{"current_components_delta",sizeof(MutableMergeRetainedComponents)},{"admission_stack",sizeof(ResourceBlockAppendAdmission)},{"resource_pack_block",sizeof(ResourcePackBlock)}};
#endif
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["failed_checks"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_PRIVATE_APPEND_SOURCE";
  report["scope"]="One fresh ordinary LoadBlocks vector;retained distinct-row source prefix plus current array/input and one actual Append additional source. No completed census,history-peak multiplication,public-vector qualification,whole Rebuild/provider/oldowner/C05/C06/E12/process cap. Existing arbitrary/spare/copy/allrefusal ResourceBlockGrowthFixture unchanged.";
  std::ofstream out(path,std::ios::binary);out<<report.dump(2)<<'\n';if(!out)return 1;std::cout<<"append_prefix_source status="<<report["status"].get<std::string>()<<" failures="<<failures<<'\n';return failures?1:0;
}
} // namespace cutum::resource_block_append_prefix_fixture
