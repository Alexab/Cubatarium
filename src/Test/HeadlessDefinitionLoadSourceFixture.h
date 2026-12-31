#pragma once
#include "Blocks/BlockDefinitionStorage.h"
#include "Test/OrdinaryNewObservation.h"
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/HeadlessDefinitionSourceEnvelope.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace cutum::headless_definition_load_source_fixture
{
using Json=nlohmann::json;
namespace fs=std::filesystem;
inline std::string Row(int index)
{
  const auto name=index==0?std::string(129,'n'):"headless_"+std::to_string(index);
  return "{\"name\":\""+name+"\",\"id\":"+std::to_string(4096+index)+
      ",\"types\":[\""+std::string(index==0?4097:129,char('a'+index%26))+"\",\"solid\",42],"
      "\"physics\":{\"preset\":\"solid\"},\"render\":{\"style\":\"cross\"}}";
}
inline void Write(const fs::path &path,const std::string &text)
{
  std::ofstream out(path,std::ios::binary);out.write(text.data(),static_cast<std::streamsize>(text.size()));
  if(!out) throw std::runtime_error("fresh authored input write failed");
}
inline size_t Expected(const std::vector<std::string> &completed)
{
  if(completed.empty()) return BoundInitialDefinitionCatalog().requested_heap_upper;
  size_t sum=0;
  for(const auto &text:completed)
    sum+=BoundCatalogCandidateSource(CatalogCandidateKind::Block,{text.size()+1,text.size(),false}).requested_heap_upper;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  // Independent use of the already accepted outer polynomial; no final-row
  // census, observed allocation peak, or new State::Current() is the oracle.
  const size_t nodes=sizeof(std::_List_node<decltype(BlockDefinitionCatalog::ById)::value_type,void*>)+
      sizeof(std::_List_node<decltype(BlockDefinitionCatalog::NameToId)::value_type,void*>);
  return 65536+8*sum+completed.size()*(nodes+32*2*sizeof(void*)+256);
#else
  return 0;
#endif
}
inline int Run(const char *reportPath)
{
  if(!reportPath || !*reportPath) return 1;
  const fs::path output(reportPath);
  if(fs::exists(output)) {std::cerr<<"fresh headless report required\n";return 1;}
  Json report={{"schema","headless-definition-load-source.v1"},{"status","FAIL"},
      {"checks",Json::array()},{"cases",Json::array()},
      {"scope","Focused source/tag/handoff assertions only. Existing SettingsComposition retains its62 Load refusal prefixes; no new generic allocator harness or provider/process claim."}};
  size_t failures=0;
  const auto check=[&](bool ok,const char *name)
  {report["checks"].push_back({{"check",name},{"passed",ok}});if(!ok){++failures;if(!report.contains("first_failure"))report["first_failure"]=name;}};
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");
    if(fs::exists(root)) throw std::runtime_error("fresh owned fixture directory required");
    fs::create_directories(root);
    for(const auto *dir:{"empty","old","wide","mixed","wrong"})fs::create_directory(root/dir);
    const std::string a="{\"name\":\"old_only\",\"id\":5300,\"types\":[\"solid\"]}";
    const auto b=Row(0);
    Write(root/"old/one.json",a);
    std::vector<std::string> wide;for(int i=0;i<17;++i){wide.push_back(Row(i));Write(root/"wide"/(std::to_string(i)+".json"),wide.back());}
    const std::string duplicate="{\"name\":\"discarded\",\"name\":\"last\",\"id\":6000,\"id\":6001,\"types\":[\"one\",false,\"two\"]}";
    const std::string ignored="{\"name\":\"\",\"id\":0,\"types\":[\"ignored\"]}";
    Write(root/"mixed/duplicate.json",duplicate);Write(root/"mixed/ignored.json",ignored);
    Write(root/"mixed/bad.json","{");Write(root/"mixed/ignored.PNG","not a JSON file");
    Write(root/"wrong/schema.json","{\"name\":7,\"id\":7000}");
    Write(root/"b.json",b);

    CatalogJsonSourceShape sourceA,sourceB,failedSource;
    std::ifstream fileA(root/"old/one.json"),fileB(root/"b.json");
    auto documentA=ParseAndCloseCatalogFileJson(fileA,CatalogJsonKind::Definitions,true,&sourceA);
    auto documentB=ParseAndCloseCatalogFileJson(fileB,CatalogJsonKind::Definitions,true,&sourceB);
    check(!fileA.is_open()&&!fileB.is_open()&&sourceA.success&&sourceB.success&&sourceA.bytes==a.size()&&sourceB.bytes==b.size(),
          "completed source shapes belong to their exact closed streams");
    check(GetLastCatalogJsonSource().bytes==sourceB.bytes && sourceA.bytes!=sourceB.bytes && documentA["name"]=="old_only",
          "sourceA survives a later sourceB while legacy TLS pointsB");
    std::ifstream bad(root/"mixed/bad.json");int parseError=0;
    try{auto unused=ParseAndCloseCatalogFileJson(bad,CatalogJsonKind::Definitions,true,&failedSource);}
    catch(const Json::exception &error){parseError=error.id;}
    check(parseError==101&&!bad.is_open()&&!failedSource.success&&failedSource.kind==CatalogJsonKind::Definitions&&failedSource.bytes>0,
          "failed same-call source is completed without success and file is closed");

    CatalogCandidateEnvelope initial,one,overflow,wrongKind;observation::Counts preflight;
    {
      observation::Scope scope;
      initial=BoundInitialDefinitionCatalog();HeadlessDefinitionSourceState state(initial);one=state.Admit(sourceA);
      auto huge=sourceA;huge.bytes=SIZE_MAX;HeadlessDefinitionSourceState large(initial);overflow=large.Admit(huge);
      auto other=sourceA;other.kind=CatalogJsonKind::Manifest;HeadlessDefinitionSourceState wrong(initial);wrongKind=wrong.Admit(other);
    }
    preflight=observation::Snapshot();
    check(initial.supported&&!initial.overflow&&initial.requested_heap_upper>0&&
          initial.shared_blocks_bytes>=sizeof(BlockDefinitionCatalog),
          "initial typed source is qualified before Load make_shared");
    check(preflight.attempts==0&&preflight.live==0&&preflight.blocks==0&&one.supported&&!one.overflow&&one.requested_heap_upper==Expected({a}),
          "same-call admission computes its source bound without requests");
    check(overflow.overflow&&!wrongKind.supported,"overflow and wrong-kind source stay unqualified");
    check(sizeof(CatalogJsonDocument)==40&&sizeof(detail::CatalogJsonSax)==136,
          "Document40 and SAX136 ABI unchanged; record sink is stack metadata");
    report["handoff"]={{"sourceA_bytes",sourceA.bytes},{"sourceB_bytes",sourceB.bytes},{"failed_source_bytes",failedSource.bytes},
        {"sourceA_bound",one.requested_heap_upper},{"preflight_attempts",preflight.attempts},
        {"document_bytes",sizeof(CatalogJsonDocument)},{"sax_bytes",sizeof(detail::CatalogJsonSax)}};

    UBlockDefinitionStorage storage;
    storage.Load((root/"empty").string());auto empty=storage.GetCatalogSnapshot();
    check(empty->ById.empty()&&empty->NameToId.empty(),"empty Load retains original empty output");
    check(empty->RetainedPublicationSourceUpper()==initial.requested_heap_upper,"headless source upper missing for empty Load");
    report["cases"].push_back({{"case","empty"},{"raw_tag",empty->RetainedPublicationSourceUpper()},{"expected",initial.requested_heap_upper}});empty.reset();
    storage.Load((root/"old").string());auto old=storage.GetCatalogSnapshot();
    (void)storage.GetById(5300);std::weak_ptr<const BlockDefinitionCatalog> oldWeak=old;
    storage.Load((root/"wide").string());auto current=storage.GetCatalogSnapshot();
    bool values=current->ById.size()==17&&current->NameToId.size()==17;
    for(int i=0;i<17;++i)
    {
      const auto &def=current->ById.at(static_cast<BlockId>(4096+i));
      const auto name=i==0?std::string(129,'n'):"headless_"+std::to_string(i);
      values=values&&def.Name==name&&def.Types==std::vector<std::string>{std::string(i==0?4097:129,char('a'+i%26)),"solid"}&&
          def.Render.Style==BlockRenderStyle::Cross&&def.Physics.Movement.Occupancy==1&&current->NameToId.at(name)==4096+i;
    }
    check(values,"17 authored outputs and scalar/schema policy unchanged");
    check(current!=old&&current->GeometryRevision()!=old->GeometryRevision()&&old->ById.at(5300).Name=="old_only",
          "full replacement lineage is fresh and retained old version unchanged");
    check(current->RetainedPublicationSourceUpper()==Expected(wide),"headless source upper missing or mismatched before candidate construction");
    report["cases"].push_back({{"case","17rows"},{"raw_tag",current->RetainedPublicationSourceUpper()},{"expected",Expected(wide)},
        {"by_id_buckets",current->ById.bucket_count()},{"name_buckets",current->NameToId.bucket_count()},{"authored_files",17}});
    old.reset();check(!oldWeak.expired(),"old source remains live through existing TLS read");
    UBlockDefinitionStorage::ReleaseThreadReads();check(oldWeak.expired(),"old pointee expires after last strong/TLS owner");oldWeak.reset();
    storage.Load((root/"mixed").string());auto mixed=storage.GetCatalogSnapshot();
    check(mixed->ById.size()==1&&mixed->NameToId.size()==1&&mixed->ById.at(6001).Name=="last"&&
        mixed->ById.at(6001).Types==std::vector<std::string>{"one","two"},"duplicate keys, parsed skip and parse-error skip unchanged");
    check(mixed->RetainedPublicationSourceUpper()==Expected({duplicate,ignored}),"source includes decoded-but-skipped file, excludes failed parse");
    report["cases"].push_back({{"case","mixed"},{"raw_tag",mixed->RetainedPublicationSourceUpper()},{"expected",Expected({duplicate,ignored})}});
    int schemaError=0;try{storage.Load((root/"wrong").string());}catch(const Json::exception &error){schemaError=error.id;}
    check(schemaError==302&&storage.GetCatalogSnapshot()==mixed,"schema exception propagates with previous publication unchanged");
    storage.Load((root/"missing").string());auto missing=storage.GetCatalogSnapshot();
    check(missing->ById.empty()&&missing->RetainedPublicationSourceUpper()==initial.requested_heap_upper,
          "filesystem error keeps original empty partial-publication policy");
    report["cases"].push_back({{"case","missing-directory"},{"raw_tag",missing->RetainedPublicationSourceUpper()},{"expected",initial.requested_heap_upper}});
    report["ordinary_new_peak_live_prefixes"]="Covered by existing unchanged SettingsComposition Load62-prefix fixture; not reimplemented here.";
    report["weak_limit"]="Pointee expiry is not a full coallocation-free measurement; no weak-shell heap claim.";
  }
  catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_HEADLESS_SOURCE";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';if(!out)return 1;
  std::cout<<"headless_definition_load_source status="<<report["status"].get<std::string>()<<" failures="<<failures<<'\n';
  return failures?1:0;
}
} // namespace cutum::headless_definition_load_source_fixture
