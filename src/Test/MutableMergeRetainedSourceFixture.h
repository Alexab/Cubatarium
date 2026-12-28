#pragma once
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include "Test/OrdinaryNewObservation.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace cutum::mutable_merge_retained_fixture
{
namespace fs=std::filesystem;using Json=nlohmann::json;
// POSTHOC verification ONLY. Never supplies/proposes production qualification.
// This diagnostic deliberately excludes shared PlaceholderCache and the M
// object/coallocation. It observes exactly this instance's owned payload.
struct Payload:StlSourceStorage
{
  using StlSourceStorage::Text;
  bool replacement{},json_stem{},yaml_stem{};
  static bool Filled(const std::string &v,size_t n,char c) noexcept {return v.size()==n&&std::all_of(v.begin(),v.end(),[c](char x){return x==c;});}
  template<class V>void Vector(const V &v){VectorBacking(v);}
  template<class T>void Map(const T &v){Hash(v);}
  void Path(const fs::path &v){Text(v.native());}
  void Definition(const BlockDefinition &v){if(Filled(v.Name,129,'n'))replacement=v.Hardness==7.0f;Text(v.Name);Text(v.DisplayName);Vector(v.Types);Map(v.DigGroups);for(const auto &s:v.Types)Text(s);for(const auto &e:v.DigGroups)Text(e.first);}
  void Manifest(const ResourcePackManifest &p){Text(p.Id);Text(p.Name);Text(p.License);Text(p.MinGameVersion);Path(p.Root);Vector(p.Depends);Vector(p.Conflicts);for(const auto &s:p.Depends)Text(s);for(const auto &s:p.Conflicts)Text(s);}
  void Descriptor(const MergedCubeDesc &d){if(d.Name=="retained_1")json_stem=Filled(d.Stems[4],513,'j');if(d.Name=="retained_2")yaml_stem=Filled(d.Stems[5],1025,'y');Text(d.Name);for(const auto &s:d.Stems)Text(s);}
  void Placeholder(const std::shared_ptr<UPlaceholderTextureCache>&){}
};
struct Row
{
  MutableMergeSourceCertificate source;observation::Counts measured;
  size_t named_payload{},output_rows{};bool no_inspection_allocations{},covers{},exact_live{},replacement{},json_stem{},yaml_stem{};
};
inline Row Capture(const UBlockMergeRegistry &owner)
{
  Row row;const auto before=observation::Snapshot();Payload actual;
  // Certificate and payload share the SAME existing lock epoch.
  owner.InspectStorage(actual,nullptr,nullptr,&row.source);
  row.replacement=actual.replacement;row.json_stem=actual.json_stem;row.yaml_stem=actual.yaml_stem;
  row.measured=observation::Snapshot();row.named_payload=actual.bytes.requested;row.output_rows=owner.GetCubeDescriptors().size();
  row.no_inspection_allocations=before.attempts==row.measured.attempts&&before.live==row.measured.live;
  row.covers=actual.bytes.supported&&!actual.bytes.overflow&&row.source.known&&!row.source.overflow&&row.source.Qualified()>=row.named_payload;
#if defined(_MSVC_STL_VERSION)&&_ITERATOR_DEBUG_LEVEL==0
  row.exact_live=row.measured.live==row.named_payload+sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>);
#endif
  return row;
}
inline Json Describe(const Row &r)
{
  return {{"current_retained_source",r.source.Qualified()},{"primary_source",r.source.primary_payload_upper},
    {"worldgen_source",r.source.worldgen_payload_upper},{"generation",r.source.generation},{"kind",static_cast<unsigned>(r.source.kind)},
    {"known",r.source.known},{"overflow",r.source.overflow},{"named_payload_verification",r.named_payload},
    {"ordinary_live",r.measured.live},{"ordinary_peak",r.measured.peak},{"attempts",r.measured.attempts},
    {"replacement",r.replacement},{"json_stem",r.json_stem},{"yaml_stem",r.yaml_stem},{"rows",r.output_rows},{"zero_request_inspection",r.no_inspection_allocations},{"source_covers_payload",r.covers},{"payload_plus_coallocation_exact_live",r.exact_live}};
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path path(reportPath);if(fs::exists(path)){std::cerr<<"fresh mutable Rebuild report required\n";return 1;}
  Json report={{"schema","mutable-merge-retained-source-fixture.v1"},{"status","FAIL"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool okay,const char *label){report["checks"].push_back({{"check",label},{"passed",okay}});if(!okay){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try{
    const auto root=path.parent_path()/(path.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh mutable Rebuild fixture root required");
    for(const auto *dir:{"full/blocks","overlay/blocks","yaml/blocks","short/blocks"})fs::create_directories(root/dir);
    const auto write=[](const fs::path &p,const std::string &text){std::ofstream f(p,std::ios::binary);f.write(text.data(),static_cast<std::streamsize>(text.size()));if(!f)throw std::runtime_error("authored input write failed");};
    const auto block=[](const std::string &name,int index,size_t width,float hardness){return Json{{"name",name},{"id",kPackBlockIdMin+900+index},
      {"displayName",std::string(width,'d')},{"hardness",hardness},{"types",Json::array({std::string(width,'t'),"solid"})},
      {"dig",{{"groups",{{"pickaxe",4},{std::string(129,'g'),3}}}}},
      {"textures",Json::array({"common","common","common","common","common","common"})}}.dump();};
    std::array<std::string,17> names;for(int i=0;i<17;++i){names[i]=i?"retained_"+std::to_string(i):std::string(129,'n');write(root/"full/blocks"/(std::to_string(i)+".json"),block(names[i],i,i?129:4097,1.0f));}
    write(root/"overlay/blocks/replace.json",block(names[0],0,257,7.0f));
    write(root/"overlay/texture_overrides.json",Json{{names[1],{{"stem",std::string(513,'j')},{"faces",Json::array({"top"})}}}}.dump());
    write(root/"yaml/texture_overrides.yaml",names[2]+":\n faces: [bottom]\n stem: "+std::string(1025,'y')+"\n");
    write(root/"short/blocks/one.json",block("retained_short",0,17,5.0f));
    ResourcePackManifest full,overlay,yaml,shortManifest;full.Id=std::string(65,'p');full.Name=std::string(257,'m');full.License=std::string(129,'l');
    full.Depends={std::string(129,'q'),"base"};full.Conflicts={std::string(65,'c')};full.MinGameVersion=std::string(33,'v');full.Root=root/"full";
    overlay.Id="replace";overlay.Root=root/"overlay";overlay.MergeMode=PackMergeMode::Override;overlay.EffectivePriority=1;
    yaml.Id="yaml";yaml.Root=root/"yaml";yaml.EffectivePriority=2;shortManifest.Id="small";shortManifest.Root=root/"short";
    const std::vector<ResourcePackManifest> packs{full,overlay,yaml},shortPacks{shortManifest};
    const std::vector<std::string> primary{full.Id,std::string(513,'P')};const std::string worldgen(1025,'W');const std::vector<std::string> shortPrimary{"small"};const std::string shortWorldgen="small";
    // Warm codec/streams/logging outside the actual ordinary-new epoch.
    {auto warm=std::make_shared<UBlockMergeRegistry>();warm->Rebuild(packs,{},16);warm->Rebuild(shortPacks,{},16);}
    std::array<Row,7> rows;bool fullValues=false,repeatValues=false,shortValues=false,unknownValues=false;
    size_t beforeUnknown{},afterUnknown{};MutableMergeSourceAggregate oneAlias,manyAliases;observation::Counts final;
    {
      observation::Scope epoch;auto owner=std::make_shared<UBlockMergeRegistry>();rows[0]=Capture(*owner);
      owner->SetPrimaryPackIds(primary);owner->SetWorldgenOwnerPackId(worldgen);rows[1]=Capture(*owner);
      owner->Rebuild(packs,{},16);rows[2]=Capture(*owner);fullValues=owner->GetCubeDescriptors().size()==17&&owner->LookupBlockName(names[0])==kPackBlockIdMin+900&&
        owner->GetCubeDescriptors().at(0).Name.size()>0; // IDs/values independently checked below by actual publication.
      owner->Rebuild(packs,{},16);rows[3]=Capture(*owner);repeatValues=owner->GetCubeDescriptors().size()==17&&owner->LookupBlockName(names[1])==kPackBlockIdMin+901;
      owner->Rebuild(shortPacks,{},16);rows[4]=Capture(*owner);shortValues=owner->GetCubeDescriptors().size()==1&&owner->LookupBlockName("retained_short")==kPackBlockIdMin+900&&owner->LookupBlockName(names[0])==BLOCK_AIR;
      owner->SetPrimaryPackIds(shortPrimary);owner->SetWorldgenOwnerPackId(shortWorldgen);rows[5]=Capture(*owner);
      // Alias visitors allocate diagnostic scratch, so observe them with the
      // same retained allocations but tracking OFF; no engine operation runs.
      {std::lock_guard lock(observation::StateMutex);observation::State.active=false;}
      {CatalogRuntimeDomain once,many;once.Merge(owner);for(int i=0;i<64;++i)many.Merge(owner);oneAlias=once.MergeRetainedSource();manyAliases=many.MergeRetainedSource();}
      {std::lock_guard lock(observation::StateMutex);observation::State.active=true;}
      BlockDefinition runtime;runtime.Name="genuinely_unfed_runtime";runtime.Types={"solid"};runtime.DigGroups.max_load_factor(0.5f);beforeUnknown=owner->RetainedMutableSourceUpper();
      owner->RegisterRuntimeBlock(runtime,{});afterUnknown=owner->RetainedMutableSourceUpper();
      // Fixture input remains a separate owner until block end; the following
      // UNKNOWN case makes no exact-live qualification claim.
      runtime=BlockDefinition{};
      owner->Rebuild(shortPacks,{},16);rows[6]=Capture(*owner);unknownValues=owner->GetCubeDescriptors().size()==2&&owner->HasRuntimeOverlay();
      owner.reset();final=observation::Snapshot();
    }
    check(rows[0].source.known&&rows[0].source.kind==MutableMergeSourceCertificate::Kind::Initial&&rows[0].source.generation==0&&rows[0].covers&&rows[0].exact_live,
      "initial typed declaration precedes default hash construction and covers exact live payload");
    check(rows[1].source.known&&rows[1].source.kind==MutableMergeSourceCertificate::Kind::Worldgen&&rows[1].source.generation==2&&rows[1].covers&&rows[1].exact_live&&rows[1].source.primary_payload_upper>0&&rows[1].source.worldgen_payload_upper>0,
      "stock primary and worldgen setters replace current retained components truthfully");
    check(fullValues&&repeatValues&&shortValues&&rows[2].replacement&&rows[2].json_stem&&rows[2].yaml_stem&&rows[3].replacement&&rows[3].json_stem&&rows[3].yaml_stem,"ordinary Rebuild values and replacement/shrink lookup semantics remain intact");
    check(rows[2].source.kind==MutableMergeSourceCertificate::Kind::Rebuild&&rows[2].source.generation==3&&rows[2].covers&&rows[2].exact_live,
      "prospective retained component declarations precede writes; full known-entry Rebuild commits current certificate only after success");
    check(rows[3].source.kind==MutableMergeSourceCertificate::Kind::Rebuild&&rows[3].source.generation==4&&rows[3].covers&&rows[3].exact_live,
      "repeat Rebuild remains a truthful current certificate rather than old operation peak history");
    check(rows[3].source.Qualified()==rows[2].source.Qualified(),"identical repeated inputs do not multiply previous source tags");
    check(rows[4].source.kind==MutableMergeSourceCertificate::Kind::Rebuild&&rows[4].source.generation==5&&rows[4].covers&&rows[4].exact_live&&rows[4].source.Qualified()<rows[3].source.Qualified(),
      "shrink releases prior row/node terms while preserving declared spare bucket and array backing");
    check(rows[5].source.known&&rows[5].source.kind==MutableMergeSourceCertificate::Kind::Worldgen&&rows[5].source.generation==7&&rows[5].covers&&rows[5].exact_live&&rows[5].source.Qualified()<rows[4].source.Qualified(),
      "shorter stock setters release erased children and retain only live component capacity allowances");
    auto overflowChild=rows[5].source;overflowChild.overflow=true;MutableMergeSourceAggregate overflowAggregate;overflowAggregate.Append(overflowChild);
    check(oneAlias.owners==1&&oneAlias.known==1&&!oneAlias.unknown&&oneAlias.Qualified()==rows[5].source.Qualified()&&manyAliases.owners==1&&manyAliases.Qualified()==oneAlias.Qualified()&&
        overflowAggregate.owners==1&&overflowAggregate.known==0&&overflowAggregate.unknown==1&&overflowAggregate.overflow&&overflowAggregate.Qualified()==0,
      "same-lock handoff deduplicates64 actual owner aliases and propagates child certificate overflow");
    report["aggregate_overflow_control"]={{"child_known",overflowChild.known},{"child_overflow",overflowChild.overflow},
      {"owners",overflowAggregate.owners},{"known",overflowAggregate.known},{"unknown",overflowAggregate.unknown},
      {"aggregate_overflow",overflowAggregate.overflow},{"qualified_upper",overflowAggregate.Qualified()}};
    check(beforeUnknown>0&&afterUnknown==0,"unsupported runtime input profile invalidates source before mutable ownership changes");
    check(unknownValues&&!rows[6].source.known&&rows[6].source.Qualified()==0,"unknown prior Rebuild preserves ordinary output without post-census source promotion");
    // runtime fixture input's default DigGroups sentinel/buckets are destroyed
    // only at the enclosing block end, therefore verify final epoch after it.
    final=observation::Snapshot();check(final.live==0&&final.blocks==0,"first observed owner and all same-call temporaries retire0");
    for(size_t i=0;i<7;++i)report["states"].push_back(Describe(rows[i]));
    bool threw=false,unknownRetry=false,freshRetry=false;size_t refusalBefore{},refusalAfter{};Row refused,unknown,fresh;observation::Counts retired;
    {
      observation::Scope epoch;auto owner=std::make_shared<UBlockMergeRegistry>();
      {std::lock_guard lock(observation::StateMutex);refusalBefore=observation::State.attempts;observation::State.fail_after=refusalBefore;}
      try{owner->Rebuild(packs,{},16);}catch(const std::bad_alloc &){threw=true;}
      {std::lock_guard lock(observation::StateMutex);refusalAfter=observation::State.refusals;observation::State.fail_after=SIZE_MAX;}
      refused=Capture(*owner);owner->Rebuild(shortPacks,{},16);unknown=Capture(*owner);unknownRetry=owner->GetCubeDescriptors().size()==1;
      owner.reset();owner=std::make_shared<UBlockMergeRegistry>();owner->Rebuild(shortPacks,{},16);fresh=Capture(*owner);freshRetry=owner->GetCubeDescriptors().size()==1;owner.reset();retired=observation::Snapshot();
    }
    check(threw&&refusalAfter==1&&refused.output_rows==0,"one actual first ActivePacks growth refusal preserves original exception and output policy");
    check(!refused.source.known&&refused.source.Qualified()==0,"allocation refusal cannot leave a valid pre-operation source certificate");
    check(unknownRetry&&!unknown.source.known&&unknown.source.Qualified()==0,"refused-owner retry never promotes an unknown retained history");
    check(freshRetry&&fresh.source.kind==MutableMergeSourceCertificate::Kind::Rebuild&&fresh.covers&&fresh.exact_live,"fresh supported owner retry publishes full current retained source");
    check(retired.live==0&&retired.blocks==0,"refused retry and fresh owner retire all ordinary allocations0");
    report["one_refusal"]={{"before_attempt",refusalBefore},{"refusals",refusalAfter},{"refused",Describe(refused)},{"unknown_retry",Describe(unknown)},{"fresh_retry",Describe(fresh)}};
    bool zero=true;for(size_t i=0;i<7;++i)zero=zero&&rows[i].no_inspection_allocations;
    check(zero&&refused.no_inspection_allocations&&unknown.no_inspection_allocations&&fresh.no_inspection_allocations,"typed verification and same-lock metadata copy issue zero allocation requests");
#if defined(_MSVC_STL_VERSION)&&_ITERATOR_DEBUG_LEVEL==0&&defined(_WIN64)
    check(sizeof(MutableMergeSourceCertificate)==40&&sizeof(MutableMergeSourceAggregate)==40&&sizeof(MutableMergeRetainedComponents)==72&&sizeof(UBlockMergeRegistry)==704&&sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)==720,
      "pinned ABI retains certificate40/entry8 and adds current component ledger72 without a new heap owner");
    report["layout"]={{"certificate",sizeof(MutableMergeSourceCertificate)},{"aggregate",sizeof(MutableMergeSourceAggregate)},
      {"registry",sizeof(UBlockMergeRegistry)},{"coallocation",sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)},
      {"merged_node",UBlockMergeRegistry::SourceLayout().merged_node},{"storage_inspector",sizeof(detail::CatalogStorageInspector)},
      {"block_receipt",sizeof(ResourceBlockSourceReceipt)},{"override_receipt",sizeof(TextureOverrideSourceReceipt)}};
#endif
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_KNOWN_REBUILD_RETAINED_SOURCE";
  report["scope"]="Mutable M current payload declaration only, supported known-entry Rebuild/stock settings. Prospective operation peaks/parser/stream/provider, M object/control, shared placeholder, wrapper/immutable old-current versions are separate. Unsupported input profiles and unknown histories remain0; supported stock mutators carry current components. All-nine binding and whole C05/C06/E12/full S0-S6 remain OPEN.";
  std::ofstream out(path,std::ios::binary);out<<report.dump(2)<<'\n';if(!out)return 1;std::cout<<"mutable_merge_retained status="<<report["status"].get<std::string>()<<" failures="<<failures<<'\n';return failures?1:0;
}
} // namespace cutum::mutable_merge_retained_fixture
