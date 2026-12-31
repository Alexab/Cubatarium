#pragma once
#include "ResourcePacks/ResourceBlockSource.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Test/OrdinaryNewObservation.h"
#include "Test/HeadlessDefinitionLoadSourceFixture.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum::resource_block_load_source_fixture
{
using Json=nlohmann::json;
namespace fs=std::filesystem;
inline std::string Row(int index)
{
  const auto name=index==0?std::string(129,'n'):"headless_"+std::to_string(index);
  return "{\"name\":\""+name+"\",\"id\":"+std::to_string(2000+index)+
      ",\"types\":[\""+std::string(index==0?4097:129,char('a'+index%26))+"\",\"solid\",42],"
      "\"physics\":{\"preset\":\"solid\"},\"render\":{\"style\":\"cross\"},"
      "\"textures\":[\"common\",\"common\",\"common\",\"common\",\"common\",\"common\"]}";
}
inline size_t ExpectedConversion(size_t bytes)
{
  // Reuse accepted C05 C(N+1,N). This is ONE conversion only, not Append.
  return BoundCatalogCandidateSource(CatalogCandidateKind::Block,{bytes+1,bytes,false}).requested_heap_upper;
}
inline bool Same(const ResourceBlockSourceReceipt &a,const ResourceBlockSourceReceipt &b)
{
  return a.files==b.files&&a.logical_bytes==b.logical_bytes&&a.parser_source_sum==b.parser_source_sum&&
      a.candidate_conversion_sum==b.candidate_conversion_sum&&a.largest_input==b.largest_input&&
      a.supported==b.supported&&a.overflow==b.overflow&&a.complete==b.complete;
}
struct Probe
{
  size_t calls{},expected_sum{},expected_bytes{},last_attempts{};
  bool okay{true},refuse{};
  static void Before(void *opaque,const ResourceBlockSourceReceipt &receipt,
      const CatalogJsonSourceShape &shape,bool closed) noexcept
  {
    auto &self=*static_cast<Probe *>(opaque);
    const auto before=observation::Snapshot();
    const auto expected=ExpectedConversion(shape.bytes);
    const auto after=observation::Snapshot();
    ++self.calls;self.expected_sum+=expected;self.expected_bytes+=shape.bytes;
    self.okay=self.okay&&closed&&shape.success&&shape.kind==CatalogJsonKind::ResourceBlocks&&
        receipt.files==self.calls&&receipt.logical_bytes==self.expected_bytes&&
        receipt.candidate_conversion_sum==self.expected_sum&&receipt.supported&&!receipt.overflow&&
        before.attempts==after.attempts&&before.live==after.live;
    self.last_attempts=after.attempts;
    if(self.refuse){std::lock_guard lock(observation::StateMutex);observation::State.fail_after=observation::State.attempts;}
  }
};
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;
  const fs::path output(reportPath);
  if(fs::exists(output)){std::cerr<<"fresh resource-block source report required\n";return 1;}
  Json report={{"schema","resource-block-source-handoff-fixture.v1"},{"status","FAIL"},
      {"checks",Json::array()},{"scope","Same-call completed JSON -> candidate source declarations in real LoadBlocks and ordinary Rebuild. No aggregate Append/vector-growth/retained mutable Merge qualification; no C05/C06/package closure."}};
  size_t failures=0;
  const auto check=[&](bool ok,const char *name){report["checks"].push_back({{"check",name},{"passed",ok}});if(!ok){++failures;if(!report.contains("first_failure"))report["first_failure"]=name;}};
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");
    if(fs::exists(root))throw std::runtime_error("fresh owned fixture directory required");
    fs::create_directories(root/"wide/blocks");fs::create_directories(root/"mixed/blocks");
    fs::create_directories(root/"single/blocks");fs::create_directories(root/"short/blocks");
    const auto write=[](const fs::path &path,const std::string &text){headless_definition_load_source_fixture::Write(path,text);};
    std::vector<std::string> rows;size_t expectedBytes=0,expectedSum=0,largest=0;
    for(int i=0;i<17;++i){rows.push_back(Row(i));write(root/"wide/blocks"/(std::to_string(i)+".json"),rows.back());
      expectedBytes+=rows.back().size();expectedSum+=ExpectedConversion(rows.back().size());largest=std::max(largest,rows.back().size());}
    write(root/"single/blocks/one.json",rows[0]);
    const std::string shortRow="{\"name\":\"only_new\",\"id\":3500,\"hardness\":78,\"textures\":[\"common\",\"common\",\"common\",\"common\",\"common\",\"common\"]}";
    write(root/"short/blocks/one.json",shortRow);
    const std::string duplicate="{\"name\":\"discarded\",\"name\":\"last\",\"id\":3000,\"id\":3001,\"types\":[\"one\",false,\"two\"],\"textures\":[\"common\",\"common\",\"common\",\"common\",\"common\",\"common\"]}";
    const std::string ignored="{\"name\":\"\",\"id\":0}";
    const std::string wrong="{\"name\":7,\"id\":3002}";
    write(root/"mixed/blocks/duplicate.json",duplicate);write(root/"mixed/blocks/ignored.json",ignored);
    write(root/"mixed/blocks/wrong.json",wrong);write(root/"mixed/blocks/bad.json","{");write(root/"mixed/blocks/not-json.PNG","not a JSON file");
    const auto manifest=[&](const char *name){ResourcePackManifest out;out.Id=name;out.Root=root/name;return out;};
    const auto wide=manifest("wide"),single=manifest("single"),mixed=manifest("mixed"),shortPack=manifest("short");

    ResourceBlockSourceReceipt direct;Probe probe;ResourceBlockSourceObserver observer{&probe,Probe::Before};
    const auto blocks=UResourcePack::LoadBlocks(wide,&direct,&observer);
    check(probe.calls==17&&probe.okay,"completed exact source is handed off before candidate conversion/Append");
    bool values=blocks.size()==17;
    for(const auto &row:blocks)values=values&&!row.Definition.Name.empty()&&row.Definition.Types.size()==2&&
        row.Definition.Id>=2000&&row.Definition.Id<2017&&
        std::all_of(row.TextureStems.begin(),row.TextureStems.end(),[](const auto &stem){return stem=="common";});
    check(values,"17 authored real ResourcePack outputs unchanged");
    check(direct.files==17&&direct.logical_bytes==expectedBytes&&direct.candidate_conversion_sum==expectedSum&&
        direct.largest_input==largest&&direct.QualifiedConversionSourceSum()==expectedSum,
        "source prefix derives only from authored logical bytes and accepted per-document C_i");
    const auto legacy=UResourcePack::LoadBlocks(wide);
    check(legacy.size()==blocks.size(),"default LoadBlocks call preserves legacy result without observer");

    // Exactly one existing ordinary-new refusal: first conversion request,
    // after real stream/DOM completion and declaration. No new prefix ladder.
    ResourceBlockSourceReceipt refused;Probe denial;denial.refuse=true;ResourceBlockSourceObserver deny{&denial,Probe::Before};
    bool badAlloc=false;observation::Counts counts;
    {observation::Scope scope;try{const auto unused=UResourcePack::LoadBlocks(single,&refused,&deny);}catch(const std::bad_alloc &){badAlloc=true;}}
    counts=observation::Snapshot();
    check(badAlloc&&denial.okay&&denial.calls==1&&counts.refusals==1&&counts.live==0&&counts.blocks==0&&
        refused.files==1&&refused.logical_bytes==rows[0].size()&&refused.candidate_conversion_sum==ExpectedConversion(rows[0].size()),
        "first candidate allocation refusal retains already-published source receipt and retires local request owners");
    report["first_candidate_refusal"]={{"threw_bad_alloc",badAlloc},{"source_files",refused.files},{"source_before_attempt",denial.last_attempts},
        {"attempts",counts.attempts},{"refusals",counts.refusals},{"live",counts.live},{"blocks",counts.blocks}};

    ResourceBlockSourceReceipt retry;Probe retryProbe;ResourceBlockSourceObserver retryObserver{&retryProbe,Probe::Before};
    const auto retried=UResourcePack::LoadBlocks(single,&retry,&retryObserver);
    check(retried.size()==1&&retryProbe.okay&&retry.files==1&&retry.candidate_conversion_sum==refused.candidate_conversion_sum,
        "exact source retry has unchanged output and declaration");
    ResourceBlockSourceReceipt mixedSource;
    const auto mixedBlocks=UResourcePack::LoadBlocks(mixed,&mixedSource);
    check(mixedBlocks.size()==1&&mixedBlocks[0].Definition.Name=="last"&&mixedBlocks[0].Definition.Id==3001&&
        mixedSource.files==3&&mixedSource.logical_bytes==duplicate.size()+ignored.size()+wrong.size()&&!mixedSource.supported&&
        mixedSource.QualifiedConversionSourceSum()==0,"duplicate/schema/empty/parse-error/non-JSON skip policy preserved; parse failure is unknown0");

    ResourceBlockSourceReceipt huge,wrongKind;CatalogJsonSourceShape shape;
    shape.success=true;shape.model_supported=true;shape.kind=CatalogJsonKind::ResourceBlocks;shape.bytes=SIZE_MAX;
    huge.Admit(shape);shape.bytes=rows[0].size();shape.kind=CatalogJsonKind::Manifest;wrongKind.Admit(shape);
    check(huge.overflow&&huge.QualifiedConversionSourceSum()==0&&!wrongKind.supported&&wrongKind.QualifiedConversionSourceSum()==0,
        "overflow/wrong-kind source never acquires qualification");
    // The normal production caller, no observer or separately supplied domain.
    auto merge=std::make_shared<UBlockMergeRegistry>();merge->Rebuild({wide},{},16);
    const auto old=merge->GetBlockFileSource();
    check(old.complete&&old.files==17&&old.logical_bytes==expectedBytes&&old.candidate_conversion_sum==expectedSum,
        "ordinary Rebuild retains completed source metadata from real LoadBlocks");
    CatalogRuntimeDomain emptyDomain;
    check(emptyDomain.MergeBlockSourceOwners()==0&&emptyDomain.MergeBlockSource().complete,
        "empty source aggregate has vacuous complete=true");
    ResourceBlockSourceReceipt unsupported=old,incomplete=old,overflowing=old;
    unsupported.supported=false;incomplete.complete=false;overflowing.files=SIZE_MAX;
    auto combine=[&](const ResourceBlockSourceReceipt &input){ResourceBlockSourceReceipt aggregate;aggregate.complete=true;aggregate.Append(old);aggregate.Append(input);return aggregate;};
    check(!combine(unsupported).complete&&!combine(incomplete).complete&&!combine(overflowing).complete&&combine(overflowing).overflow,
        "source aggregate completeness rejects unsupported/incomplete and sum overflow");
    CatalogRuntimeDomain one,many;one.Merge(merge);for(int i=0;i<64;++i)many.Merge(merge);
    check(one.MergeBlockSourceOwners()==1&&many.MergeBlockSourceOwners()==1&&one.MergeBlockSource().complete&&many.MergeBlockSource().complete&&Same(one.MergeBlockSource(),many.MergeBlockSource())&&
        one.Catalogs().known_storage_bytes==many.Catalogs().known_storage_bytes,
        "real Merge identity visitor deduplicates64 source/payload aliases together");
    merge->Rebuild({shortPack},{},16);const auto current=merge->GetBlockFileSource();
    check(current.complete&&current.files==1&&current.logical_bytes==shortRow.size()&&current.candidate_conversion_sum==ExpectedConversion(shortRow.size())&&
        current.candidate_conversion_sum!=old.candidate_conversion_sum,"next Rebuild resets source prefix without historical tag multiplication");
    BlockDefinition runtime;runtime.Name="unfed_runtime";runtime.Types={"solid"};runtime.DigGroups.max_load_factor(0.5f);merge->RegisterRuntimeBlock(runtime,{});
    check(merge->RetainedMutableSourceUpper()==0,"unsupported runtime input and unknown prior backing never gain full-owner source qualification");
    report["ordinary_owner"]={{"old_files",old.files},{"old_conversion_sum",old.candidate_conversion_sum},
        {"current_files",current.files},{"current_conversion_sum",current.candidate_conversion_sum},{"alias64_owners",many.MergeBlockSourceOwners()},
        {"mutable_owner_source_upper",merge->RetainedMutableSourceUpper()},{"append_growth_source_upper",0}};
    check(sizeof(CatalogJsonDocument)==40&&sizeof(detail::CatalogJsonSax)==136,"Document40/SAX136 unchanged");
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0 && defined(_WIN64)
    static_assert(sizeof(ResourceBlockSourceReceipt)==80);
    report["layout"]={{"receipt",sizeof(ResourceBlockSourceReceipt)},{"merge_registry",sizeof(UBlockMergeRegistry)},
        {"merge_coallocation",sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)},{"document",sizeof(CatalogJsonDocument)},
        {"sax",sizeof(detail::CatalogJsonSax)},{"source_only_registry_delta",sizeof(ResourceBlockSourceReceipt)},
        {"original_json_receipt_bytes",48},{"append_metadata_bytes",sizeof(ResourceBlockSourceReceipt)-48},
        {"source_only_registry_delta_scope","current block-file receipt includes JSON48+Append32;not total mutable registry delta"},
        {"override_source_receipt",sizeof(TextureOverrideSourceReceipt)},{"mutable_source_certificate",sizeof(MutableMergeSourceCertificate)},{"mutable_components",sizeof(MutableMergeRetainedComponents)},
        {"total_source_registry_delta_from_851",sizeof(ResourceBlockSourceReceipt)+sizeof(TextureOverrideSourceReceipt)+sizeof(MutableMergeSourceCertificate)+sizeof(MutableMergeRetainedComponents)},
        {"storage_inspector",sizeof(detail::CatalogStorageInspector)},
        {"definition_publication_inspector",sizeof(DefinitionPublicationInspector)},
        {"publication_root_inspector",sizeof(CatalogPublicationRootInspector)},
        {"storage_census",sizeof(CatalogStorageCensus)},
        {"catalog_object_kinds",static_cast<size_t>(CatalogObjectKind::Count)}};
#endif
  }
  catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_JSON_SOURCE_HANDOFF";
  report["remaining"]={"Aggregate Append vector growth/current old backing;mutable Merge setters/synthetic/runtime/flush/unregister;override JSON/YAML;wrapper Blocks separation and all-nine runtime binding;whole C05/C06/E12/full matrix remain OPEN."};
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';if(!out)return 1;
  std::cout<<"resource_block_source status="<<report["status"].get<std::string>()<<" failures="<<failures<<'\n';return failures?1:0;
}
} // namespace cutum::resource_block_load_source_fixture
