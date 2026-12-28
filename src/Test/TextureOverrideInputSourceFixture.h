#pragma once
#include "ResourcePacks/ResourcePack.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideSourceInput.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include "Test/OrdinaryNewObservation.h"
#include <array>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <nlohmann/json.hpp>

namespace cutum::texture_override_input_source_fixture
{
namespace fs=std::filesystem;using Json=nlohmann::json;
inline bool Same(const TextureOverrideMap &a,const TextureOverrideMap &b)
{
  if(a.size()!=b.size())return false;
  for(const auto &[name,rows]:a){const auto it=b.find(name);if(it==b.end()||rows.size()!=it->second.size())return false;
    for(size_t i=0;i<rows.size();++i)if(rows[i].Stem!=it->second[i].Stem||rows[i].Faces!=it->second[i].Faces)return false;}
  return true;
}
struct Probe
{
  size_t events{},last_bytes{},denial_bytes{},denial_attempt{};bool okay{true},deny{};
  static void Before(void *opaque,const TextureOverrideSourceReceipt &out,bool json,
      size_t bytes,size_t lines,size_t commas,bool completed) noexcept
  {
    auto &v=*static_cast<Probe *>(opaque);const auto before=observation::Snapshot();
    const auto bound=json?BoundTextureOverrideJsonSource({bytes+1,bytes,false}):BoundTextureOverrideYamlSource({bytes,lines,commas,false});
    // Initial JSON fixed constructor declaration precedes its completed DOM.
    const auto expected=json&&!completed?BoundTextureOverrideConversion(0,0).requested_heap_upper:bound.requested_heap_upper;
    const auto after=observation::Snapshot();++v.events;
    v.okay=v.okay&&out.logical_bytes==bytes&&out.conversion_source_sum==expected&&out.supported&&!out.overflow&&
        (!json||!completed||bytes>0)&&before.attempts==after.attempts&&before.live==after.live;
    v.last_bytes=bytes;
    if(v.deny&&bytes==16){v.denial_bytes=bytes;v.denial_attempt=after.attempts;
      std::lock_guard lock(observation::StateMutex);observation::State.fail_after=observation::State.attempts;}
  }
};
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);
  if(fs::exists(output)){std::cerr<<"fresh texture-override source report required\n";return 1;}
  Json report={{"schema","texture-override-source-handoff-fixture.v1"},{"status","FAIL"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool ok,const char *name){report["checks"].push_back({{"check",name},{"passed",ok}});if(!ok){++failures;if(!report.contains("first_failure"))report["first_failure"]=name;}};
  try{
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh owned fixture directory required");
    for(const auto *dir:{"json/blocks","yaml/blocks","bad","empty"})fs::create_directories(root/dir);
    const auto write=[](const fs::path &path,const std::string &text){std::ofstream f(path,std::ios::binary);f.write(text.data(),static_cast<std::streamsize>(text.size()));if(!f)throw std::runtime_error("authored write failed");};
    const std::string json=R"({"stone":{"stem":"json_top","faces":["top"]},"ignored":false})";
    const std::string yaml="stone:\n faces: [bottom]\n stem: yaml_bottom\n# comment\nempty:\n faces: [unknown]\n";
    write(root/"json/texture_overrides.json",json);write(root/"json/texture_overrides.yaml",yaml);
    write(root/"yaml/texture_overrides.yaml",yaml);write(root/"bad/texture_overrides.json","{");
    write(root/"json/blocks/stone.json","{\"name\":\"stone\",\"id\":"+std::to_string(kPackBlockIdMin+700)+",\"textures\":[\"old\",\"old\",\"old\",\"old\",\"old\",\"old\"]}");
    ResourcePackManifest jp,yp;jp.Id="json";jp.Root=root/"json";yp.Id="yaml";yp.Root=root/"yaml";yp.EffectivePriority=1;
    TextureOverrideSourceReceipt js;Probe jprobe;TextureOverrideSourceObserver jobserver{&jprobe,Probe::Before};
    const auto jvalue=UResourcePack::LoadTextureOverrideMap(jp,&js,&jobserver);
    check(jprobe.events==2&&jprobe.okay&&js.json_files==1&&js.yaml_files==0&&js.logical_bytes==json.size()&&
        js.conversion_source_sum==BoundTextureOverrideJsonSource({json.size()+1,json.size(),false}).requested_heap_upper,
        "ordinary JSON producer declares exact completed source before conversion and preserves JSON-over-YAML priority");
    check(jvalue.size()==1&&jvalue.at("stone")[0].Stem=="json_top"&&jvalue.at("stone")[0].Faces==std::vector<int>{4},"authored JSON output policy unchanged");
    TextureOverrideSourceReceipt ys;Probe yprobe;TextureOverrideSourceObserver yobserver{&yprobe,Probe::Before};
    const auto yvalue=UResourcePack::LoadTextureOverrideMap(yp,&ys,&yobserver);
    const auto input=MeasureTextureOverrideYamlInput(yaml);const auto ybound=BoundTextureOverrideYamlSource(input);
    check(yprobe.okay&&yprobe.events==yaml.size()+1&&ys.yaml_files==1&&ys.json_files==0&&ys.logical_bytes==yaml.size()&&
        ys.conversion_source_sum==ybound.requested_heap_upper,"ordinary YAML producer counts each peek once and REPLACES current prefix before allocations");
    std::istringstream oldInput(yaml);const auto oldValue=ParseTextureOverridesYaml(oldInput);
    check(Same(yvalue,oldValue)&&yvalue.size()==1&&yvalue.at("stone")[0].Stem=="yaml_bottom"&&yvalue.at("stone")[0].Faces==std::vector<int>{5},
        "same original YAML parser keeps whitespace/comments/unknown-face/empty partial-result semantics");
    check(Same(UResourcePack::LoadTextureOverrideMap(yp),oldValue),"normal no-observer call keeps ordinary YAML values");

    // Explicit repeated lookahead/consumption, including bulk default xsgetn.
    std::stringbuf underlying("a,\nb");TextureOverrideSourceReceipt counted;detail::TextureOverrideFileSource file(counted,false);
    {detail::CountedTextureOverrideYamlBuffer buffer(&underlying,file);
      const auto a=buffer.sgetc();for(int i=0;i<7;++i)check(buffer.sgetc()==a&&counted.logical_bytes==1,"repeated unconsumed peek is idempotent");
      check(buffer.sbumpc()==a&&counted.logical_bytes==1,"uflow consumes a pending lookahead without admitting twice");
      char two[2]{};check(buffer.sgetn(two,2)==2&&two[0]==','&&two[1]=='\n'&&counted.logical_bytes==3&&file.Yaml.lines==2&&file.Yaml.commas==1,"default xsgetn consumes exact counted prefix");
      check(buffer.sgetc()=='b'&&buffer.sgetc()=='b'&&counted.logical_bytes==4,"next lookahead admitted once");
      buffer.sbumpc();check(buffer.sgetc()==std::char_traits<char>::eof()&&buffer.sgetc()==std::char_traits<char>::eof()&&counted.logical_bytes==4,"EOF lookahead does not invent source bytes");}
    file.Invalidate();file.YamlPeek('x');check(!counted.supported&&counted.QualifiedConversionSourceSum()==0,"invalid source never requalifies after a later prefix update");
    std::istringstream states("last line");auto *originalBuffer=states.rdbuf();std::ios::iostate produced{};TextureOverrideSourceReceipt stateSource;
    {detail::TextureOverrideFileSource source(stateSource,false);detail::CountedTextureOverrideYamlBuffer buffer(states.rdbuf(),source);
      {detail::ScopedTextureOverrideYamlBuffer scope(states,&buffer,source);std::string line;while(std::getline(states,line)){}produced=states.rdstate();}}
    check(static_cast<std::istream &>(states).rdbuf()==originalBuffer&&states.rdstate()==produced&&(produced&std::ios::eofbit)&&(produced&std::ios::failbit),"rdbuf restoration preserves produced EOF/fail flags");

    std::istringstream entryFailed("must not be consumed");entryFailed.setstate(std::ios::eofbit|std::ios::failbit);
    const auto entryFlags=entryFailed.rdstate();auto *entryBuffer=static_cast<std::istream &>(entryFailed).rdbuf();
    TextureOverrideSourceReceipt entrySource;bool entryPreserved=false;
    {detail::TextureOverrideFileSource source(entrySource,false);detail::CountedTextureOverrideYamlBuffer buffer(entryBuffer,source);
      {detail::ScopedTextureOverrideYamlBuffer scope(entryFailed,&buffer,source);std::string line;
        entryPreserved=entryFailed.rdstate()==entryFlags&&!std::getline(entryFailed,line);}}
    check(entryPreserved&&entryFailed.rdstate()==entryFlags&&static_cast<std::istream &>(entryFailed).rdbuf()==entryBuffer&&
        !entrySource.supported&&entrySource.QualifiedConversionSourceSum()==0,"entry EOF/fail flags survive installation and restoration; unread input staysunknown0");

    const std::string measured="wide:\n faces: [sides,top,bottom]\n stem: "+std::string(4097,'s')+"\n";
    std::istringstream borrowed(measured);TextureOverrideSourceReceipt measuredSource;bool semantic=false;observation::Counts measuredCounts;
    {observation::Scope observe;detail::TextureOverrideFileSource source(measuredSource,false);detail::CountedTextureOverrideYamlBuffer buffer(borrowed.rdbuf(),source);
      detail::ScopedTextureOverrideYamlBuffer restore(borrowed,&buffer,source);const auto value=ParseTextureOverridesYaml(borrowed);
      semantic=value.size()==1&&value.at("wide")[0].Stem.size()==4097&&value.at("wide")[0].Faces.size()==6;}
    measuredCounts=observation::Snapshot();const auto declared=BoundTextureOverrideYamlSource(MeasureTextureOverrideYamlInput(measured));
    check(semantic&&declared.supported&&!declared.overflow&&measuredSource.logical_bytes==measured.size()&&
        measuredCounts.peak<=declared.requested_heap_upper&&measuredCounts.live==0&&measuredCounts.blocks==0,
        "real parser+counter conversion epoch fits predetermined source polynomial and retires0 with borrowed input separate");
    report["conversion"]={{"source_bytes",measured.size()},{"source_upper",declared.requested_heap_upper},{"ordinary_peak",measuredCounts.peak},{"attempts",measuredCounts.attempts},{"final_live",measuredCounts.live},
        {"counter_locale_source_upper",BoundTextureOverrideYamlCounterSource().requested_heap_upper}};

    // One meaningful source-order refusal at first line growth; getline may
    // retain its original fail/partial policy rather than throw bad_alloc.
    const std::string refusedText=std::string(4097,'w')+":\n stem: value\n";std::istringstream refusalStream(refusedText);
    TextureOverrideSourceReceipt refused;Probe denial;denial.deny=true;TextureOverrideSourceObserver d{&denial,Probe::Before};bool empty=false;
    {observation::Scope observe;detail::TextureOverrideFileSource source(refused,false,&d);detail::CountedTextureOverrideYamlBuffer buffer(refusalStream.rdbuf(),source);
      detail::ScopedTextureOverrideYamlBuffer restore(refusalStream,&buffer,source);const auto value=ParseTextureOverridesYaml(refusalStream);empty=value.empty();}
    const auto refusedCounts=observation::Snapshot();
    check(denial.denial_bytes==16&&empty&&refusedCounts.refusals>=1&&!refused.supported&&refused.QualifiedConversionSourceSum()==0&&
        refusedCounts.live==0&&refusedCounts.blocks==0,"line-growth refusal occurs after prefix declaration; original getline partial policy stays unknown0 and retires0");
    report["one_refusal"]={{"declared_before_bytes",denial.denial_bytes},{"attempt",denial.denial_attempt},{"refusals",refusedCounts.refusals},{"final_live",refusedCounts.live}};
    TextureOverrideSourceReceipt bad;const auto badResult=LoadTextureOverrides(root/"bad",&bad);check(badResult.empty()&&!bad.supported&&bad.QualifiedConversionSourceSum()==0,"malformed JSON stays empty/error-skipped with sourceunknown0");
    auto merge=std::make_shared<UBlockMergeRegistry>();merge->Rebuild({jp,yp},{},16);const auto owner=merge->GetOverrideFileSource();
    check(owner.complete&&owner.supported&&owner.json_files==1&&owner.yaml_files==1&&owner.logical_bytes==json.size()+yaml.size()&&
        owner.conversion_source_sum==js.conversion_source_sum+ys.conversion_source_sum,"real Rebuild retains both ordinary override source contributions once");
    CatalogRuntimeDomain one,many;one.Merge(merge);for(int i=0;i<64;++i)many.Merge(merge);
    check(one.MergeBlockSourceOwners()==1&&many.MergeBlockSourceOwners()==1&&one.MergeOverrideSource().complete&&many.MergeOverrideSource().complete&&
        one.MergeOverrideSource().conversion_source_sum==many.MergeOverrideSource().conversion_source_sum,"source/payload join in same existing lock deduplicates64 aliases");
    check(merge->GetMutableSourceCertificate().kind==MutableMergeSourceCertificate::Kind::Rebuild&&merge->RetainedMutableSourceUpper()>0,"coherent known-entry Rebuild has separate retained source;override operation receipt is not its certificate");
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0 && defined(_WIN64)
    static_assert(sizeof(TextureOverrideSourceReceipt)==56);
    report["layout"]={{"override_receipt",sizeof(TextureOverrideSourceReceipt)},{"merge_registry",sizeof(UBlockMergeRegistry)},
      {"merge_coallocation",sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)},{"locale",sizeof(std::locale)},
      {"source_only_registry_delta_from_c605",sizeof(TextureOverrideSourceReceipt)},
      {"current_pre_override_registry",504},{"current_pre_override_coallocation",520},
      {"append_metadata_delta",sizeof(ResourceBlockSourceReceipt)-48},{"retained_metadata_delta",sizeof(MutableMergeSourceCertificate)},{"current_components_delta",sizeof(MutableMergeRetainedComponents)},
      {"expected_registry_from_layout",504+sizeof(TextureOverrideSourceReceipt)+sizeof(ResourceBlockSourceReceipt)-48+sizeof(MutableMergeSourceCertificate)+sizeof(MutableMergeRetainedComponents)},
      {"expected_coallocation_from_layout",520+sizeof(TextureOverrideSourceReceipt)+sizeof(ResourceBlockSourceReceipt)-48+sizeof(MutableMergeSourceCertificate)+sizeof(MutableMergeRetainedComponents)}};
    check(sizeof(UBlockMergeRegistry)==504+sizeof(TextureOverrideSourceReceipt)+sizeof(ResourceBlockSourceReceipt)-48+sizeof(MutableMergeSourceCertificate)+sizeof(MutableMergeRetainedComponents)&&
        sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)==520+sizeof(TextureOverrideSourceReceipt)+sizeof(ResourceBlockSourceReceipt)-48+sizeof(MutableMergeSourceCertificate)+sizeof(MutableMergeRetainedComponents),
        "MSVC registry/coallocation includes independent override56+Append32+retained40+components72 metadata once");
#endif
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["failed_checks"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_OVERRIDE_SOURCE_HANDOFF";
  report["scope"]="Actual normal JSON/YAML file producers and identical YAML parser body;source-only conversion bound incl typed counter locale before allocations. Borrowed input/DOM/file/provider,prior retained M,aggregate block Append/setters/synthetic/overlay/wrapper/eight families remain separate0/OPEN. No process cap or C05/C06/package closure.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';if(!out)return 1;
  std::cout<<"texture_override_source status="<<report["status"].get<std::string>()<<" failures="<<failures<<'\n';return failures?1:0;
}
} // namespace cutum::texture_override_input_source_fixture
